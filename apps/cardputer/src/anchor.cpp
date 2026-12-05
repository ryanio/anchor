#include <math.h>
#include <stdio.h>
#include <string.h>

#include "../../../platform/common/freshness.h"
#include "art.h"
#include "brand_palette.h"
#include "motion.h"
#include "snapshot_rows.h"
#include "standalone.h"
#include "ui.h"
#include "view.h"

// Anchor on the Cardputer: trending tokens, read and drawn on the unit itself.
//
// This is an app pack: it lives in the Anchor repository and is built against
// flint, at platform/cardputer in this repository. Nothing here is in flint's
// tree. See ../README.md and flint's docs/APPS.md.
//
// The unit fetches public OpenSea discovery data over its own Wi-Fi
// (standalone.cpp) and draws it here with flint's primitives. There is no
// desktop on the other end of the cable, and nothing this view does can ask
// for a signature, a purchase or a transfer: the keys move a cursor, open a
// token and step between its facets.
namespace {

constexpr const char *FIRMWARE = "flint-anchor 0.1.0";

// How long the identity screen holds before the trending list shows. Any key skips it, and it shows
// once per boot: somebody reopening Anchor from the menu has already read it.
constexpr uint32_t STANDALONE_INTRO_MS = 2000;

// Tilt to page was here and is deliberately gone.
//
// Tipping the right hand edge down paged forward and the left edge back, sending exactly what Tab
// and shift-Tab send. It worked, and it was removed after being felt in a hand: a unit carried
// around, set down, and picked up again pages itself, and a panel that changes because of how
// somebody happened to be holding it is not a feature they can tell apart from a fault. The gesture
// that survives is the one on the device that is already in a hand for a reason — Maze reads tilt to
// roll its marble, where the tilt *is* the input rather than a side effect of carrying something.
//
// Tab and shift-Tab still page, and the strip still takes a swipe. Nothing else changed.

constexpr int SEGS_MAX = 6;

// A list surface's rows and a detail surface's lines, held the same way and for the same reason.
//
// Twelve is not how many rows the host may send: it is how many this table holds at once, and the
// parser keeps a window of that size around the selected row rather than the first twelve, so the
// row somebody is looking at is always one of them however long the real list is. The strip under
// the rows counts against the true total the host sent, not against what survived the window, which
// is the difference between a panel that says "4 of 23" and one that quietly says "4 of 12".
// Twenty, not twelve, so the offline snapshot (snapshot_rows.h) fits whole: a list that kept twelve
// of twenty rows would be a partial answer drawn as the whole one. One browse slot exists, so the
// eight extra rows cost about 350 bytes once.
constexpr int ROWS_MAX = 20;
static_assert(ROWS_MAX >= (int)snapshot_rows::COUNT, "the browse list must hold the whole snapshot");
constexpr int LINES_MAX = 8;

enum Kind : uint8_t { KIND_NONE, KIND_TILE, KIND_BAR, KIND_LIST, KIND_DETAIL };
enum Emphasis : uint8_t { EM_GROUND, EM_RAISED, EM_ACTIVE };

enum Token : uint8_t {
	GROUND,
	RAISED,
	SUNKEN,
	INK,
	INK_DIM,
	INK_STRONG,
	ACCENT,
	POSITIVE,
	NEGATIVE,
	WARNING,
	LINE,
	TOKEN_COUNT
};

// flint's own palette, read before main. Not a guess at Anchor's colours: this
// view holds none of its own and wears the firmware it is running inside, which
// `enter` refreshes from flint's chrome.
uint16_t palette[TOKEN_COUNT] = {ui::BG,    ui::PANEL, ui::BG,  ui::FG,   ui::DIM, ui::FG,
                                 ui::CORAL, ui::GOOD,  ui::BAD, ui::WARN, ui::RULE};

// The same table, read again from whatever flint's chrome is wearing now. The initializer above runs
// before main, when that is flint's coral, and `appBegin` moves the chrome to Anchor's brand after.
void syncPaletteToChrome()
{
	const uint16_t now[TOKEN_COUNT] = {ui::BG,    ui::PANEL, ui::BG,  ui::FG,   ui::DIM, ui::FG,
	                                   ui::CORAL, ui::GOOD,  ui::BAD, ui::WARN, ui::RULE};
	memcpy(palette, now, sizeof(palette));
}

struct Seg {
	// Forty rather than the twenty-six a wire segment needs, because the browse strip draws a whole
	// sentence through this: "asking OpenSea what is trending" is thirty-one characters and at
	// twenty-six it read "asking OpenSea what is tr.", which is a status bar admitting it has no
	// room for the status. Font0 is six pixels a character, so forty is the width of the panel and
	// nothing shorter is a real limit. It costs no RAM at all: `Slot`'s union is sized by `rows`
	// (twelve of them), and six of these are still well inside that.
	char text[40];
	uint16_t color;
};

// One row of a list surface: `{ label, value?, icon?, tone? }` off the wire.
struct Row {
	char label[24];
	char value[14];
	// The icon is a character the host's key config chose, and that config writes Font Awesome
	// private use codepoints (config/panel.json is full of them, written as "\uf1fc" and the like).
	// This panel has no such
	// font, so `takeText` folds those to nothing and this holds the empty string, which is the
	// honest outcome and the reason the gutter is reserved per list rather than per row: rows whose
	// icons all vanished keep their labels on the same left edge as rows that never had one.
	char icon[4];
	// Whether the row carried a tone at all, kept rather than folded into a resolved colour because
	// the two ends have to agree on what an absent tone means and it is not one colour: the host's
	// own renderer draws an untoned icon in the accent and an untoned reading in the row's ink, and
	// that ink is the strong one when the row is the selected one. See renderList in
	// apps/streamdeck/src/svg.ts, which is the same surface drawn for a Stream Deck.
	bool hasTone;
	uint16_t tone;
};

// One labelled line of a detail surface: `{ label, value, tone? }`.
struct Line {
	char label[20];
	char value[20];
	bool hasTone;
	uint16_t tone;
};

struct Slot {
	bool used;
	// Set whenever a frame touches this slot, cleared once `draw()` has repainted it. Segment
	// readings (clock, cpu, memory) change on most ticks, and a slot's own draw already clears its
	// rect before it paints — so only redrawing what a frame actually named turns a full-panel flash
	// every second into a redraw of the one tile that changed.
	bool dirty;
	uint8_t kind;
	bool sel;
	int16_t x, y, w, h;

	// A tile's label, and a detail's title. One field rather than two because a slot is one surface
	// at a time and the second name would be a second thing to keep in step for no new capability.
	char label[24];
	char value[16];
	// Eight held a tile's badge, which is a reading like "+4%". A detail's badge is a word, and
	// "TRENDING" is exactly nine bytes with its terminator, so eight drew "TRENDIN." on the first
	// surface that used one.
	char badge[12];
	uint16_t tone;
	uint8_t emphasis;
	bool hasMeter;
	float meter;

	// A sentence under the rows: a list's `empty` and a detail's `footer`. The same field for the
	// same reason `label` carries a title: both are prose the rows above cannot say for themselves,
	// and no surface has both.
	char caption[64];

	// List: which row the host says is current, as an index into `rows` below rather than into what
	// the host sent, and -1 for none. `first` is where the kept window starts and `total` is how
	// many rows actually arrived, which together are what let the strip count honestly.
	int16_t selected;
	int16_t first;
	int16_t total;
	// The first visible row. Carried across frames rather than derived, so a cursor moving one row
	// scrolls the window by one the way flint's own list does (src/views/setup.cpp, drawPicking)
	// instead of jumping the selection back to the middle on every repaint.
	int16_t top;
	bool iconGutter;

	// The three kinds are mutually exclusive, and a fixed table of eleven slots pays for the
	// largest member eleven times over. A union is what keeps a list surface from costing every
	// tile in the table 528 bytes of rows it will never hold. The counts live outside it, so that
	// `Slot next = {}` zeroes them whatever the union's first member happens to be.
	union {
		Seg segs[SEGS_MAX];
		Row rows[ROWS_MAX];
		Line lines[LINES_MAX];
	};
	uint8_t segCount;
	uint8_t rowCount;
	uint8_t lineCount;
};

// What the browse screen was last drawn from. Every one of these is compared rather than polled on
// a timer, so the panel repaints when the thing on it changed and not once a second: a redraw
// nobody can see a difference in is a flash bought for nothing. The reasons are compared by pointer
// on purpose — they are compiled-in sentences from one table, never strings off the network, so
// pointer equality is exactly sentence equality here.
size_t lastStandaloneCount = 0;
standalone::Status lastStandaloneStatus = standalone::Status::Disabled;
const char *lastStandaloneReason = nullptr;
size_t lastHolderCount = 0;
size_t lastEventCount = 0;
const char *lastHoldersReason = nullptr;
const char *lastActivityReason = nullptr;
// The age the browse strip last drew, so a repaint happens when that label changes and not on every
// tick. Minute resolution keeps it to at most one repaint a minute.
char lastAgeLabel[16] = "";

// Two seconds naming what this is before the list starts, for whoever just picked the unit up off a
// table and has never seen Anchor before. Any key ends it. Zero means "not showing"; tick() sets it
// the first time this boot that the view opens.
uint32_t standaloneIntroUntil = 0;
bool standaloneIntroShown = false;

// ------------------------------------------------------------------- helpers

// Every string that reaches the panel goes through here. The panel's fonts are
// ASCII and the payload is UTF-8 written by somebody else: a collection name
// can carry anything at all, and the em dash Anchor uses for a missing reading
// has to survive as something visible rather than as nothing.
void takeText(char *out, size_t n, const char *src)
{
	if (src == nullptr) {
		out[0] = '\0';
		return;
	}
	char folded[128];
	ui::asciify(src, folded, sizeof(folded));
	snprintf(out, n, "%s", folded);
}

// ------------------------------------------------------------------ drawing

void drawBar(const Slot &s)
{
	M5GFX &g = ui::gfx();
	g.fillRect(s.x, s.y, s.w, s.h, palette[SUNKEN]);
	g.drawFastHLine(s.x, s.y + s.h - 1, s.w, palette[LINE]);
	g.setFont(&fonts::Font0);

	const int right = s.x + s.w - 3;
	const int middle = s.y + s.h / 2;
	int x = s.x + 3;
	for (uint8_t i = 0; i < s.segCount && x < right; i++) {
		if (s.segs[i].text[0] == '\0') {
			continue;
		}
		if (i > 0) {
			// A drawn rule rather than a bar character. asciify folds the middle
			// dot Anchor writes inside a segment into a bar, and two different
			// separators that look identical is one separator.
			g.drawFastVLine(x + 1, s.y + 4, s.h - 9, palette[LINE]);
			x += 6;
		}
		ui::clip(s.segs[i].text, x, middle, right - x, s.segs[i].color, palette[SUNKEN],
		         textdatum_t::middle_left);
		x += (int)g.textWidth(s.segs[i].text) + 4;
	}
}

// A reading sitting at the right hand end of a row, and how much of the row it leaves for the
// label. Measured in whatever font the caller has set, which is Font2 at both call sites below:
// Font2 is proportional, so measuring is the only way to know, and a label trimmed to a character
// count would run underneath "0.0412 ETH" and stop short of "$4".
//
// The reading is capped at three fifths of the width rather than given whatever it asks for,
// because a row where the number won is a row with no name on it, and the name is what somebody
// scrolling is reading. Both halves are drawn through ui::clip, so whichever one is over budget
// ends in a period instead of running off the panel.
int readingRoom(const char *value, int width)
{
	if (value == nullptr || value[0] == '\0') {
		return 0;
	}
	const int budget = width * 3 / 5;
	const int measured = (int)ui::gfx().textWidth(value);
	return (measured < budget ? measured : budget) + 6;
}

// Font0 is six pixels a character, and the four left over are the gap between an icon and the
// label beside it. At eight they touched.
constexpr int LIST_PAD = 4;
// The cursor lives in a gutter of its own, always reserved, so the labels sit on one left edge
// whether or not the row they are on is the selected one. A list whose text stepped sideways
// under the cursor would read as the list moving rather than the cursor.
constexpr int LIST_CURSOR_W = 3;
constexpr int LIST_ICON_W = 10;
// The strip is Font0 rather than a row of its own: a whole 15 pixel row spent on "4 of 23" is a
// row of the actual list, and on a panel with six of them that is a sixth of the screen.
// 12 rather than 9 since the strip also carries an "[ok] opens" keycap, whose border needs 11 rows;
// on this panel's list slot six rows still fit above it.
constexpr int LIST_STRIP_H = 12;

// How many rows fit, and whether a strip at the bottom has to say where in the list they are. Also
// moves the window, which is why it takes the slot mutably.
struct ListLayout {
	int visible;
	bool windowed;
};

ListLayout layoutList(Slot &s)
{
	const int rowH = ui::LINE_H;
	ListLayout l;
	l.visible = (s.h - 1) / rowH;
	l.windowed = s.total > l.visible;
	if (l.windowed) {
		l.visible = (s.h - 1 - LIST_STRIP_H) / rowH;
	}
	if (l.visible < 1) {
		l.visible = 1;
	}

	// setup.cpp's three lines: move the window only as far as it takes to keep the cursor inside
	// it. The clamp after them is this file's own, because the host resends the whole list every
	// frame, and a list that got shorter would otherwise leave the window past the end of it.
	if (s.selected >= 0) {
		if (s.selected < s.top) {
			s.top = s.selected;
		} else if (s.selected >= s.top + l.visible) {
			s.top = (int16_t)(s.selected - l.visible + 1);
		}
	}
	const int last = s.rowCount - l.visible;
	if (s.top > last) {
		s.top = (int16_t)(last < 0 ? 0 : last);
	}
	if (s.top < 0) {
		s.top = 0;
	}
	return l;
}

// Rows `from` to `to` of the list, both indices into `s.rows` inside the window, painted exactly as
// a full paint paints them.
//
// A full paint is this over every visible row; an arrow press is this over the rows around where the
// cursor was and where it is. Both go through here so they cannot drift apart, and the order is the
// full paint's order inside a clip rectangle around the band being painted: the ground, then the
// cursor's band, then each row's text, including the rows either side of the band, clipped. The
// same operations in the same order onto the same pixels leave what a full paint would have left.
//
// Font2's cell is 16 pixels and a row is 15, so a row's text cell starts one pixel up, on the last
// line of the row above, and fills it with its own ground. A row whose ground changes (the one the
// cursor left, the one it reached) therefore changes a line of the row above it, and a partial
// paint has to start a row higher than the cursor's rows. drawCursorMove does; the sim frames in
// the PR compare that against full paints of the same states.
//
// The selected row's band is painted before any text so that the row below it cannot erase the
// tail of a descender when it clears its own ground: only one row here has a ground of its own.
void paintListRows(const Slot &s, int visible, int from, int to)
{
	M5GFX &g = ui::gfx();
	const int rowH = ui::LINE_H;
	const int bandY = s.y + (from - s.top) * rowH;
	const int bandH = (to - from + 1) * rowH;
	g.setClipRect(s.x, bandY, s.w, bandH);
	g.fillRect(s.x, bandY, s.w, bandH, palette[GROUND]);

	const int cursorRow = s.selected - s.top;
	if (cursorRow >= 0 && cursorRow < visible) {
		const int y = s.y + cursorRow * rowH;
		g.fillRect(s.x, y, s.w, rowH, palette[RAISED]);
		// A bar in the gutter rather than a tone over the row, for drawTile's reason: a row that
		// announced focus by changing colour would be indistinguishable from a row whose reading
		// had gone negative.
		g.fillRect(s.x + 1, y + 1, LIST_CURSOR_W, rowH - 2, palette[ACCENT]);
	}

	const int right = s.x + s.w - LIST_PAD;
	const int labelX = s.x + LIST_PAD + LIST_CURSOR_W + (s.iconGutter ? LIST_ICON_W : 0);
	const int first = from - 1 > s.top ? from - 1 : s.top;
	for (int index = first; index <= to + 1 && index < s.top + visible; index++) {
		if (index >= s.rowCount) {
			break;
		}
		const Row &r = s.rows[index];
		const bool on = index == s.selected;
		const uint16_t ground = on ? palette[RAISED] : palette[GROUND];
		const int middle = s.y + (index - s.top) * rowH + rowH / 2;
		const uint16_t ink = on ? palette[INK_STRONG] : palette[INK];

		if (s.iconGutter && r.icon[0] != '\0') {
			g.setFont(&fonts::Font0);
			ui::clip(r.icon, s.x + LIST_PAD + LIST_CURSOR_W + 1, middle, LIST_ICON_W,
			         r.hasTone ? r.tone : palette[ACCENT], ground, textdatum_t::middle_left);
		}

		g.setFont(&fonts::Font2);
		const int room = readingRoom(r.value, s.w - LIST_PAD * 2);
		ui::clip(r.label, labelX, middle, right - labelX - room, ink, ground,
		         textdatum_t::middle_left);
		if (room > 0) {
			ui::clip(r.value, right, middle, room, r.hasTone ? r.tone : ink, ground,
			         textdatum_t::middle_right);
		}
	}
	g.clearClipRect();
}

// The strip under a windowed list: "[ok] opens", and where in the list the cursor is.
//
// Counted against what the host sent rather than against what this table kept, which is the whole
// point of tracking `first`: a strip reading "4 of 12" on a list of 23 is a plausible number that is
// not the number it claims to be.
void paintListStrip(const Slot &s)
{
	M5GFX &g = ui::gfx();
	g.setClipRect(s.x, s.y, s.w, s.h);
	const int right = s.x + s.w - LIST_PAD;
	char strip[32];
	const int at = s.selected >= 0 ? s.first + s.selected + 1 : s.first + s.top + 1;
	snprintf(strip, sizeof(strip), "%d of %d", at, (int)s.total);
	const int y = s.y + s.h - LIST_STRIP_H;
	g.fillRect(s.x, y, s.w, LIST_STRIP_H, palette[GROUND]);
	g.drawFastHLine(s.x, y, s.w, palette[LINE]);
	g.setFont(&fonts::Font0);
	ui::clip(strip, right, y + 3, s.w / 2, palette[INK_DIM], palette[GROUND],
	         textdatum_t::top_right);
	if (s.selected >= 0) {
		ui::clip("[ok] opens", s.x + 3, y + 3, s.w / 2, palette[INK_DIM], palette[GROUND],
		         textdatum_t::top_left);
	}
	g.clearClipRect();
}

// Rows on a screen: the surface a page becomes on a device with one screen instead of eight keys,
// and the one this panel exists to draw at the offsite: a list of trending tokens somebody scrolls
// with the arrow keys.
//
// Selection belongs to whoever built the rows and the window is this end's, because only this end
// knows how many rows its rect has room for. Which is why this takes a mutable slot: `top` is
// remembered between frames, exactly as flint's own list remembers `pickTop` in
// src/views/setup.cpp, so a cursor walking down the list scrolls it by one row at the bottom edge
// rather than recentring under the reader's eyes every repaint.
void drawList(Slot &s)
{
	M5GFX &g = ui::gfx();
	// Nothing this function draws may leave the rect it was given, and unlike a tile it cannot
	// promise that by arithmetic: a row is 15 pixels whatever the slot is, so a slot ten rows tall
	// holds six of them and a slot ten pixels tall holds most of one. The panel asks the driver to
	// hold the line instead, here and in both painters above. Each clears it, because it is global
	// state on the display and a slot that left it set would trim whatever painted next.
	g.setClipRect(s.x, s.y, s.w, s.h);
	g.fillRect(s.x, s.y, s.w, s.h, palette[GROUND]);

	if (s.rowCount == 0) {
		// An empty list says why it is empty. When the host did not say, this says that much rather
		// than leaving a rectangle somebody has to guess the meaning of: a blank panel and a panel
		// with nothing to put on it are different states and look identical.
		g.setFont(&fonts::Font2);
		ui::clip(s.caption[0] != '\0' ? s.caption : "nothing to show", s.x + s.w / 2,
		         s.y + s.h / 2, s.w - LIST_PAD * 2, palette[INK_DIM], palette[GROUND],
		         textdatum_t::middle_center);
		g.clearClipRect();
		return;
	}
	g.clearClipRect();

	const ListLayout l = layoutList(s);
	int last = s.top + l.visible - 1;
	if (last > s.rowCount - 1) {
		last = s.rowCount - 1;
	}
	paintListRows(s, l.visible, s.top, last);
	if (l.windowed) {
		paintListStrip(s);
	}
}

// One thing, in full: a title, labelled lines under it, and a footer the contract says is never
// truncated. The surface a row opens into, which is the other half of browsing a list on a device
// whose screen is the only place a reading can go.
void drawDetail(const Slot &s)
{
	M5GFX &g = ui::gfx();
	// Held inside its own rect by the driver, for drawList's reason: the title band is 18 pixels and
	// the footer takes what the sentence needs, neither of which shrinks to fit a slot that is
	// smaller than both.
	g.setClipRect(s.x, s.y, s.w, s.h);
	g.fillRect(s.x, s.y, s.w, s.h, palette[GROUND]);

	constexpr int PAD = 4;
	const int right = s.x + s.w - PAD;
	const int rowH = ui::LINE_H;

	// The footer is measured off the bottom before anything else is laid out, and it takes as many
	// rows as it needs. The contract says this one is never truncated because it is where a card
	// says that approving happens somewhere else, and a panel that cut that sentence in half would
	// be making a different claim about what this device can do. So it costs a line of the reading
	// rather than losing its second half: Font0 is six pixels a character, so a 240 wide slot wraps
	// it at about 38.
	constexpr int FOOT_H = 9;
	constexpr int FOOT_LINES = 3;
	char footer[FOOT_LINES][ui::WRAP_MAX];
	int footCount = 0;
	int bottom = s.y + s.h;
	if (s.caption[0] != '\0') {
		footCount = ui::wrap(s.caption, (s.w - PAD * 2) / 6, footer, FOOT_LINES);
		bottom -= footCount * FOOT_H + 2;
	}

	const int top = s.y + ui::TITLE_H + 1;
	int room = (bottom - top) / rowH;
	if (room < 0) {
		room = 0;
	}
	// What did not fit. Counted against what the host sent rather than against what the wire table
	// kept, so a detail cut short by the screen and one cut short by LINES_MAX say the same true
	// thing. And it is said rather than left to be inferred from a reading that stops early: a
	// number somebody cannot see is survivable, a number somebody does not know exists is how a
	// partial answer gets read as the whole one.
	//
	// It goes in the title band beside the badge rather than on a row of its own, which is not
	// tidiness. A 105 pixel slot holds four of these rows, so spending one on the words "1 more"
	// hides a second line in order to admit to the first, and the panel ends up showing three of
	// five readings to say that it is showing four.
	const int shown = s.lineCount < room ? s.lineCount : room;
	const int missing = (int)s.total - shown;

	// The badge shares the title's band for the same reason: a panel this size has four lines to
	// spend and a one word badge is not worth one of them.
	//
	// Drawn as a filled pill in the warning colour with the ground's ink through it, which is what
	// the same surface is on a Stream Deck (renderDetail in apps/streamdeck/src/svg.ts), and the title is
	// in the strong ink there rather than the accent, so it is in the strong ink here too. A badge
	// is a thing stuck to a name: it has to read as attached to that name on both devices, and it
	// is the one place this file draws a filled shape it did not have to.
	int titleRoom = s.w - PAD * 2;
	g.setFont(&fonts::Font0);
	if (s.badge[0] != '\0') {
		const int width = (int)g.textWidth(s.badge) + 10;
		const int height = 12;
		g.fillRoundRect(right - width, s.y + 3, width, height, height / 2, palette[WARNING]);
		ui::clip(s.badge, right - width / 2, s.y + 3 + height / 2, width - 4, palette[SUNKEN],
		         palette[WARNING], textdatum_t::middle_center);
		titleRoom -= width + 6;
	}
	if (missing > 0) {
		// Quiet ink rather than the warning colour, because the badge beside it is already wearing
		// that and two marks in one band in one colour read as one mark. The claim it makes is
		// small: there is more of this than the panel is showing.
		char more[16];
		snprintf(more, sizeof(more), "+%d", missing);
		ui::clip(more, s.x + PAD + titleRoom, s.y + 5, 28, palette[INK_DIM], palette[GROUND],
		         textdatum_t::top_right);
		titleRoom -= (int)g.textWidth(more) + 6;
	}
	g.setFont(&fonts::Font2);
	ui::clip(s.label, s.x + PAD, s.y + 1, titleRoom, palette[INK_STRONG], palette[GROUND],
	         textdatum_t::top_left);
	g.drawFastHLine(s.x, s.y + ui::TITLE_H - 1, s.w, palette[LINE]);

	if (footCount > 0) {
		g.drawFastHLine(s.x, bottom, s.w, palette[LINE]);
		g.setFont(&fonts::Font0);
		for (int i = 0; i < footCount; i++) {
			ui::clip(footer[i], s.x + PAD, bottom + 2 + i * FOOT_H, s.w - PAD * 2, palette[INK_DIM],
			         palette[GROUND], textdatum_t::top_left);
		}
	}

	for (int i = 0; i < shown; i++) {
		const Line &l = s.lines[i];
		const int middle = top + i * rowH + rowH / 2;
		g.setFont(&fonts::Font2);
		const int reading = readingRoom(l.value, s.w - PAD * 2);
		ui::clip(l.label, s.x + PAD, middle, right - (s.x + PAD) - reading, palette[INK_DIM],
		         palette[GROUND], textdatum_t::middle_left);
		if (reading > 0) {
			ui::clip(l.value, right, middle, reading, l.hasTone ? l.tone : palette[INK],
			         palette[GROUND], textdatum_t::middle_right);
		}
	}
	g.clearClipRect();
}

// The first thing a stranger sees once standalone data is ready: what this is, and where to go
// read the code, before it drops into a grid of ticker symbols that mean nothing without that
// context. A printed card on the table is the reliable way to hand someone a scannable link at
// arm's length — this screen is the on device echo of it, not a substitute for one.
void drawStandaloneIntro()
{
	M5GFX &g = ui::gfx();
	ui::clearBody(palette[GROUND]);
	g.setFont(&fonts::Font4);
	ui::clip("Anchor", ui::W / 2, 14, ui::W - 12, palette[ACCENT], palette[GROUND],
	         textdatum_t::top_center);
	g.setFont(&fonts::Font2);
	// Shorter than it was, because it did not fit. "open source, no wallet on this screen" is
	// thirty-six characters and Font2 gives about thirty-six on a 228 pixel line, so `ui::clip`
	// trimmed the last word and drew "on this scre." — a sentence about not holding a wallet,
	// cut off mid-word, on the screen that is meant to reassure somebody holding a stranger's
	// device. Visible in one screenshot and invisible in the source, which is the whole of
	// AGENTS.md's "do not ship a visual change you have only reasoned about".
	ui::clip("open source, no wallet here", ui::W / 2, 50, ui::W - 12, palette[INK],
	         palette[GROUND], textdatum_t::top_center);
	g.setFont(&fonts::Font0);
	// A build with no key will never be live, so it does not promise to be: it browses the snapshot.
	char tagline[40];
	if (standalone::state().status == standalone::Status::Disabled) {
		snprintf(tagline, sizeof(tagline), "trending tokens, snapshot %s", snapshot_rows::date());
	} else {
		snprintf(tagline, sizeof(tagline), "trending tokens, live from OpenSea");
	}
	ui::clip(tagline, ui::W / 2, 76, ui::W - 12, palette[INK_DIM], palette[GROUND],
	         textdatum_t::top_center);
	ui::clip("hack it: github.com/ryanio/anchor", ui::W / 2, 90, ui::W - 12, palette[INK_DIM],
	         palette[GROUND], textdatum_t::top_center);
	ui::clip("any key starts", ui::W / 2, 106, ui::W - 12, palette[LINE], palette[GROUND],
	         textdatum_t::top_center);
}

// ------------------------------------------------------------------- browse
//
// Browsing trending tokens with nothing plugged in, which is what this device is for.
//
// AGENTS.md settled it: "The Cardputer and the pulse display are wholly independent devices. The
// cable is for flashing them." This mode was built host side first — the same three facets, the same
// state shape, in `#browseDetail` in apps/streamdeck/src/panel.ts — and it only worked on a cable, which is
// exactly the inconsistency that section was written about. So it lives here now, over
// `standalone.cpp`'s own fetches, and the host path it replaced is gone.
//
// Two things this deliberately keeps from the host:
//
//   1. **The facets, in that order.** Overview, then Holders, then Activity — decreasing certainty:
//      what the thing is, then who holds it, then what just happened to it.
//   2. **The refusal.** A facet never draws holders or activity belonging to a different token than
//      the one open. `panel.ts`'s `#browseDepth` compares ids for this reason and so does
//      `depthIsOurs` below: rows under the wrong name are indistinguishable from rows that are
//      simply wrong, and AGENTS.md puts that failure above every other one here.
//
// And one thing it cannot keep: the host's footer says "esc: back", and escape on this keyboard
// never reaches a view. flint takes a bare backtick before any view sees it — the exit convention,
// "no screen can hold anyone" (src/view.cpp) — so backing out of a facet is backspace here, with
// fn and backtick as the escape this keyboard can actually type. The footer says what the device
// has, not what the other end of a cable had.

constexpr int BROWSE_STRIP_H = 18;
constexpr const char *BROWSE_FACETS[] = {"Overview", "Holders", "Activity"};
constexpr int BROWSE_FACET_COUNT = 3;

// The row somebody is on, the facet they are in, and whether anything is open at all. `browseToken`
// is a *copy*, taken when the row opened: the trending list refreshes underneath this every sixty
// seconds and rows move, so an index would quietly come to mean a different token while its holders
// were still on screen. The copy is re-resolved by chain and address on every frame so its readings
// stay live, and it keeps that identity so the depth check has something stable to compare against.
int browseSel = 0;
int browseFacet = 0;
bool browseOpen = false;
standalone::Token browseToken;
// When the open token's reading arrived. It follows the list while the token is still on it and
// stops when the token drops off, so a reading kept after it left the list keeps its own age.
uint32_t browseTokenAt = 0;
bool browseTokenDated = false;
// The open token came from the dated snapshot, not a live list. It stays a snapshot reading until it
// is closed, even if a live list lands meanwhile: its price was never live, and the strip says so.
bool browseFromSnapshot = false;

// With no live list (no key, no Wi-Fi, still joining, or a fetch that failed before any list landed)
// the browse list is the dated snapshot instead of an empty screen. The first live list replaces it.
bool snapshotShown()
{
	return standalone::tokenCount == 0;
}

size_t listCount()
{
	return snapshotShown() ? snapshot_rows::COUNT : standalone::tokenCount;
}

const standalone::Token &listRow(size_t i)
{
	return snapshotShown() ? snapshot_rows::rows()[i] : standalone::tokens[i];
}

// Why the list is the snapshot, in the room the strip leaves after "snapshot Dec 5": the state's own
// sentence when it fits, a shorter one of the same meaning when it does not. Compiled-in strings only.
const char *snapshotReason(const standalone::State &st)
{
	constexpr size_t ROOM = 23;
	if (st.reason != nullptr && strlen(st.reason) <= ROOM) {
		return st.reason;
	}
	switch (st.status) {
	case standalone::Status::Disabled:
		return "no key in this build";
	case standalone::Status::NoCredentials:
		return "no wi-fi: open Setup";
	case standalone::Status::Joining:
		return "joining wi-fi";
	case standalone::Status::Fetching:
		return "asking OpenSea";
	case standalone::Status::Failed:
		return "live fetch failed";
	case standalone::Status::Online:
		return "waiting for live";
	}
	return "offline";
}

// The body, held across frames rather than built on the stack, because `drawList` keeps its scroll
// position in `Slot::top` and a slot rebuilt every frame is a list that snaps back to the top under
// the reader's eyes on every repaint. Reset deliberately, in `browseReset`, when the thing being
// looked at actually changes.
Slot browseBody;

void browseReset()
{
	browseBody.top = 0;
	browseBody.selected = -1;
	browseBody.rowCount = 0;
	browseBody.lineCount = 0;
	browseBody.total = 0;
	browseBody.first = 0;
	browseBody.caption[0] = '\0';
	browseBody.badge[0] = '\0';
	browseBody.label[0] = '\0';
	browseBody.iconGutter = false;
}

Row &pushRow(Slot &s)
{
	Row &r = s.rows[s.rowCount++];
	memset(&r, 0, sizeof(r));
	return r;
}

// Is this depth actually this token's? The whole safety property, in one line, on purpose.
bool depthIsOurs()
{
	return standalone::detailIsForToken(standalone::detail(), browseToken);
}

// Why a facet has nothing in it. Never a blank list: a facet empty because the request has not gone
// out yet, one empty because OpenSea refused the key, and one empty because the token genuinely has
// no swaps are three different things and look identical as an empty rectangle.
//
// As the list's caption rather than as a row in it, which is a correction. A row's label is
// twenty-four bytes — a width chosen for "1. 0xabcd..1234" — so "asking OpenSea who holds this"
// reached the glass as "asking OpenSea who hold", a sentence about waiting that was itself cut off.
// The caption is sixty-four and `drawList` centres it across the whole panel in the larger font,
// which is the one place on this screen a sentence has room to be a sentence. The subject is not
// lost by dropping the header row with it: the strip above says which token and which facet.
void setReason(Slot &s, const standalone::State &facet)
{
	s.rowCount = 0;
	takeText(s.caption, sizeof(s.caption), facet.reason);
}

// A facet's first row: which facet this is, what it is about, and how much of it there is. The same
// row `panel.ts`'s `#facetHeader` draws, and it is what keeps the subject on screen inside the list
// itself — a Holders list whose own first row says which token it belongs to cannot be misread as
// another token's, whatever else is on the panel.
void pushHeader(Slot &s, const char *value)
{
	Row &r = pushRow(s);
	char text[32];
	snprintf(text, sizeof(text), "%s %s", BROWSE_FACETS[browseFacet],
	         browseToken.symbol[0] != '\0' ? browseToken.symbol : browseToken.name);
	takeText(r.label, sizeof(r.label), text);
	takeText(r.value, sizeof(r.value), value);
	r.hasTone = true;
	r.tone = palette[ACCENT];
}

void buildTrendingRows(Slot &s, const standalone::State &st)
{
	// The same row the host's browse list draws — label the symbol, value the price, tone the
	// direction of the day. Not the change percentage: that is what Overview is one keypress away
	// for, and a row carrying both is a row with no room for a name.
	const size_t count = listCount();
	for (size_t i = 0; i < count && s.rowCount < ROWS_MAX; i++) {
		const standalone::Token &t = listRow(i);
		Row &r = pushRow(s);
		takeText(r.label, sizeof(r.label), t.symbol[0] != '\0' ? t.symbol : t.name);
		takeText(r.value, sizeof(r.value), t.price);
		r.hasTone = true;
		r.tone = t.changePositive ? palette[POSITIVE] : palette[NEGATIVE];
	}
	s.total = (int16_t)s.rowCount;
	s.first = 0;
	if (s.rowCount == 0) {
		s.selected = -1;
		// drawList centres this when there are no rows, which is the one place a whole sentence
		// fits: six words about why the screen is empty, in the middle of the screen that is empty.
		takeText(s.caption, sizeof(s.caption), st.reason);
		return;
	}
	if (browseSel >= (int)s.rowCount) {
		browseSel = (int)s.rowCount - 1;
	}
	s.selected = (int16_t)browseSel;
}

void buildOverview(Slot &s)
{
	s.kind = KIND_DETAIL;
	char title[32];
	if (browseToken.name[0] != '\0' && browseToken.symbol[0] != '\0') {
		snprintf(title, sizeof(title), "%s (%s)", browseToken.name, browseToken.symbol);
	} else {
		snprintf(title, sizeof(title), "%s",
		         browseToken.symbol[0] != '\0' ? browseToken.symbol : browseToken.name);
	}
	takeText(s.label, sizeof(s.label), title);
	takeText(s.badge, sizeof(s.badge), BROWSE_FACETS[0]);
	// The keys this device actually has, on the surface they act on. A Cardputer handed to somebody
	// at a venue comes with no manual, and neither tab nor backspace is a gesture anyone guesses.
	if (browseFromSnapshot) {
		char caption[48];
		snprintf(caption, sizeof(caption), "recorded %s, not live  [del] back", snapshot_rows::date());
		takeText(s.caption, sizeof(s.caption), caption);
	} else {
		takeText(s.caption, sizeof(s.caption), "[tab] Holders, Activity  [del] back");
	}

	// The same four readings `tokenOverviewLines` draws host side, in the same order. A second
	// opinion about what a token's summary is would be how one of the two quietly starts reporting a
	// different volume from the other.
	struct {
		const char *label;
		const char *value;
		bool toned;
	} rows[] = {
	    {"Price", browseToken.price, false},
	    {"24h", browseToken.change, true},
	    {"Volume", browseToken.volume, false},
	    {"Chain", browseToken.chain, false},
	};
	for (const auto &row : rows) {
		if (s.lineCount >= LINES_MAX) {
			break;
		}
		Line &l = s.lines[s.lineCount++];
		memset(&l, 0, sizeof(l));
		takeText(l.label, sizeof(l.label), row.label);
		takeText(l.value, sizeof(l.value), row.value);
		l.hasTone = row.toned;
		l.tone = browseToken.changePositive ? palette[POSITIVE] : palette[NEGATIVE];
	}
	s.total = (int16_t)s.lineCount;
}

void buildHolders(Slot &s)
{
	// The snapshot recorded prices, not holders, and with no network there is nothing to ask.
	if (browseFromSnapshot) {
		setReason(s, {standalone::Status::Online, "the snapshot has prices only"});
		return;
	}
	const standalone::Detail &d = standalone::detail();
	// The refusal, before a single row is read. `d` holds one item's worth of depth, and between
	// opening a second token and its fetch landing it still holds the first token's.
	if (!depthIsOurs()) {
		setReason(s, {standalone::Status::Fetching, "asking OpenSea who holds this"});
		return;
	}
	if (d.holderCount == 0) {
		setReason(s, d.holders);
		return;
	}
	pushHeader(s, d.totals[0] != '\0' ? d.totals : "--");
	if (d.health[0] != '\0') {
		// The API's own judgement of how concentrated the supply is, in its own word, rather than a
		// number this device would have to explain. STRONG, HEALTHY, CONCERNING, BAD.
		Row &r = pushRow(s);
		takeText(r.label, sizeof(r.label), "Distribution");
		takeText(r.value, sizeof(r.value), d.health);
		r.hasTone = true;
		r.tone = palette[INK_DIM];
	}
	for (size_t i = 0; i < d.holderCount && s.rowCount < ROWS_MAX; i++) {
		Row &r = pushRow(s);
		char label[28];
		snprintf(label, sizeof(label), "%d. %s", (int)i + 1, d.holderRows[i].who);
		takeText(r.label, sizeof(r.label), label);
		takeText(r.value, sizeof(r.value), d.holderRows[i].share);
	}
}

void buildActivity(Slot &s)
{
	if (browseFromSnapshot) {
		setReason(s, {standalone::Status::Online, "the snapshot has prices only"});
		return;
	}
	const standalone::Detail &d = standalone::detail();
	if (!depthIsOurs()) {
		setReason(s, {standalone::Status::Fetching, "asking OpenSea what just traded"});
		return;
	}
	if (d.eventCount == 0) {
		setReason(s, d.activity);
		return;
	}
	// "7 swaps", not "7". A bare number at the right hand end of a header row is a reading with no
	// unit, and this column holds dollars on every other row of every other facet.
	char count[12];
	snprintf(count, sizeof(count), "%d swap%s", (int)d.eventCount, d.eventCount == 1 ? "" : "s");
	pushHeader(s, count);
	for (size_t i = 0; i < d.eventCount && s.rowCount < ROWS_MAX; i++) {
		const standalone::Event &e = d.eventRows[i];
		Row &r = pushRow(s);
		char label[28];
		snprintf(label, sizeof(label), "%s %s", e.side, e.counter);
		takeText(r.label, sizeof(r.label), label);
		takeText(r.value, sizeof(r.value), e.value);
		r.hasTone = true;
		r.tone = e.buy ? palette[POSITIVE] : palette[NEGATIVE];
	}
}

// Rows kept on screen while the unit cannot refresh them are stale: the network is gone or the last
// fetch failed. A refresh in flight is not stale, the rows are as fresh as the last success.
bool listIsStale(const standalone::State &st)
{
	return st.status == standalone::Status::Failed || st.status == standalone::Status::Joining ||
	       st.status == standalone::Status::NoCredentials;
}

// "stale" alone for a reading under a minute old that cannot be refreshed, because "stale, just now"
// contradicts itself; "stale, 4m ago" once there is an age worth saying.
void staleLabel(const char *age, char *out, size_t n)
{
	if (strcmp(age, "just now") == 0) {
		snprintf(out, n, "stale");
	} else {
		snprintf(out, n, "stale, %s", age);
	}
}

// "just now" or "4m ago" for a reading that arrived at `at`, or empty when it never arrived.
void ageLabel(bool dated, uint32_t at, char *out, size_t n)
{
	if (!dated) {
		out[0] = '\0';
		return;
	}
	anchor_freshness::formatAge(anchor_freshness::age(millis(), at, true), out, n,
	                            anchor_freshness::Resolution::Minutes);
}

// The age the strip draws right now, whichever of the list or the open token it is describing.
void currentAgeLabel(char *out, size_t n)
{
	if (browseOpen) {
		ageLabel(browseTokenDated, browseTokenAt, out, n);
		return;
	}
	uint32_t at = 0;
	const bool dated = standalone::tokenCount > 0 && standalone::listFetchedAt(at);
	ageLabel(dated, at, out, n);
}

// True once each time the strip's age label changes, which is at most once a minute.
bool ageLabelChanged()
{
	char now[sizeof(lastAgeLabel)];
	currentAgeLabel(now, sizeof(now));
	if (strcmp(now, lastAgeLabel) == 0) {
		return false;
	}
	snprintf(lastAgeLabel, sizeof(lastAgeLabel), "%s", now);
	return true;
}

// The strip over the browse body: what is being looked at, or why there is nothing to look at.
//
// Which of those it says is decided by what the body is about to draw, and the rule is that the
// screen never says the same sentence twice. An empty list already carries its reason across the
// middle of the panel, in the largest type on the screen, so a strip repeating it above is noise
// where context should be. A list with rows in it has no room for a reason, so the strip takes it.
// And with a token open the strip is that token — its symbol and the chain it is on — because the
// facet's own header row is already carrying the facet's state.
//
// Forty characters of Font0 is the whole width, which is why the sentence never shares the strip
// with anything.
void drawBrowseStrip(const standalone::State &st, bool bodyHasRows)
{
	Slot s = {};
	s.used = true;
	s.kind = KIND_BAR;
	s.x = 0;
	s.y = 0;
	s.w = ui::W;
	s.h = BROWSE_STRIP_H;
	Seg &first = s.segs[s.segCount++];
	if (browseOpen) {
		takeText(first.text, sizeof(first.text),
		         browseToken.symbol[0] != '\0' ? browseToken.symbol : browseToken.name);
		first.color = palette[ACCENT];
		// Which of the three, always, including while a facet is still empty. A facet that says
		// nothing but "asking OpenSea" is a facet whose name has to come from somewhere.
		Seg &facet = s.segs[s.segCount++];
		takeText(facet.text, sizeof(facet.text), BROWSE_FACETS[browseFacet]);
		facet.color = palette[INK];
		if (browseFromSnapshot) {
			// Where its numbers came from instead of an age, in the warning colour: they were
			// recorded on that day and are not live. The price is on Overview, one key away.
			Seg &when = s.segs[s.segCount++];
			snprintf(when.text, sizeof(when.text), "snapshot %s", snapshot_rows::date());
			when.color = palette[WARNING];
			drawBar(s);
			return;
		}
		// The price rather than the chain, which Overview already carries as a reading. Somebody two
		// facets deep in a holder list has left every number about the token itself behind, and the
		// price is the one worth keeping in front of them.
		Seg &price = s.segs[s.segCount++];
		takeText(price.text, sizeof(price.text), browseToken.price);
		price.color = palette[INK_DIM];
		// How old that price is. Last, because the three before it say what is open and this only
		// qualifies it, and warning-coloured when nothing can refresh it.
		char age[16];
		ageLabel(browseTokenDated, browseTokenAt, age, sizeof(age));
		if (age[0] != '\0') {
			Seg &when = s.segs[s.segCount++];
			const bool stale = listIsStale(st);
			if (stale) {
				staleLabel(age, when.text, sizeof(when.text));
			} else {
				snprintf(when.text, sizeof(when.text), "%s", age);
			}
			when.color = stale ? palette[WARNING] : palette[INK_DIM];
		}
	} else if (snapshotShown()) {
		// The snapshot list: its date first, so no reason can clip it, then why it is not live.
		snprintf(first.text, sizeof(first.text), "snapshot %s", snapshot_rows::date());
		first.color = palette[WARNING];
		Seg &why = s.segs[s.segCount++];
		takeText(why.text, sizeof(why.text), snapshotReason(st));
		why.color = st.status == standalone::Status::Failed ? palette[WARNING] : palette[INK_DIM];
	} else if (st.status == standalone::Status::Online) {
		takeText(first.text, sizeof(first.text), "trending");
		first.color = palette[ACCENT];
		Seg &how = s.segs[s.segCount++];
		char age[16];
		currentAgeLabel(age, sizeof(age));
		if (age[0] != '\0') {
			snprintf(how.text, sizeof(how.text), "live, %s", age);
		} else {
			takeText(how.text, sizeof(how.text), st.reason);
		}
		how.color = palette[INK_DIM];
	} else if (bodyHasRows) {
		// Rows with a reason over them are rows the unit cannot currently refresh, or is refreshing.
		// The age goes first so a long reason can never clip it: "stale, 4m ago" is the part a
		// person holding the unit needs, and the sentence says why.
		char age[16];
		currentAgeLabel(age, sizeof(age));
		const bool stale = listIsStale(st);
		if (age[0] != '\0') {
			if (stale) {
				staleLabel(age, first.text, sizeof(first.text));
			} else {
				snprintf(first.text, sizeof(first.text), "%s", age);
			}
			first.color = stale ? palette[WARNING] : palette[INK_DIM];
			Seg &why = s.segs[s.segCount++];
			takeText(why.text, sizeof(why.text), st.reason);
			why.color = st.status == standalone::Status::Failed ? palette[WARNING] : palette[INK_DIM];
		} else {
			takeText(first.text, sizeof(first.text), st.reason);
			first.color =
			    st.status == standalone::Status::Failed ? palette[WARNING] : palette[INK_DIM];
		}
	} else {
		takeText(first.text, sizeof(first.text), "trending");
		first.color = palette[ACCENT];
	}
	drawBar(s);
}

// Keep the open token's readings live without letting its identity move. The list is refetched
// every sixty seconds and a row can change position or fall off it entirely; chain and address are
// matched together, and a token that has left the list keeps the readings it had when it was opened
// rather than picking up whichever token inherited its row.
void refreshBrowseToken()
{
	if (browseFromSnapshot) {
		return;
	}
	for (size_t i = 0; i < standalone::tokenCount; i++) {
		if (standalone::sameTokenIdentity(standalone::tokens[i], browseToken)) {
			browseToken = standalone::tokens[i];
			browseTokenDated = standalone::listFetchedAt(browseTokenAt);
			return;
		}
	}
}

// What the trending list on the glass was painted from, so an arrow press can repaint only the rows
// the cursor crossed. Every input to the strip and the rows is here: if any of them has changed since,
// the cheap paint would leave part of the old screen up, so it refuses and the full paint runs.
struct ListFrame {
	bool valid;
	size_t count;
	standalone::Status status;
	const char *reason;
	bool dated;
	uint32_t fetchedAt;
	char age[16];
};
ListFrame listFrame = {};

// Where the cursor was before the arrow presses since the last paint, or -1 when nothing but the
// cursor asked for this paint. Set by browseKey, consumed by draw().
int cursorMovedFrom = -1;

void rememberListFrame(const standalone::State &st)
{
	listFrame.valid = true;
	listFrame.count = standalone::tokenCount;
	listFrame.status = st.status;
	listFrame.reason = st.reason;
	listFrame.dated = standalone::listFetchedAt(listFrame.fetchedAt);
	currentAgeLabel(listFrame.age, sizeof(listFrame.age));
}

// The arrow keys on the trending list, which is most of what anybody does with this unit.
//
// A full paint clears and redraws the strip, six rows and the position line: all 123 pixel rows of
// the body, plus flint's status bar after it. Moving the cursor one row changes two list rows, a
// line of the row above them and the "3 of 8" line, so this repaints three rows and the position
// line, 57 pixel rows, under half the body. That is arithmetic about area, not a measured frame
// time: nothing here has timed the SPI transfer on a unit. It falls back to the full paint whenever
// the window has to scroll, the data or its age changed, or the last thing painted was not this
// list.
bool drawCursorMove(int from)
{
	if (!listFrame.valid || browseOpen) {
		return false;
	}
	const standalone::State st = standalone::state();
	uint32_t at = 0;
	const bool dated = standalone::listFetchedAt(at);
	char age[sizeof(listFrame.age)];
	currentAgeLabel(age, sizeof(age));
	if (standalone::tokenCount != listFrame.count || st.status != listFrame.status ||
	    st.reason != listFrame.reason || dated != listFrame.dated ||
	    (dated && at != listFrame.fetchedAt) || strcmp(age, listFrame.age) != 0) {
		return false;
	}
	Slot &s = browseBody;
	if (s.kind != KIND_LIST || from < 0 || from >= s.rowCount || browseSel >= s.rowCount) {
		return false;
	}
	const int16_t top = s.top;
	s.selected = (int16_t)browseSel;
	const ListLayout l = layoutList(s);
	if (s.top != top) {
		return false;  // the window scrolled, so every row moved
	}
	// A row above the cursor's rows too: see paintListRows for the pixel that row shares.
	int lo = (from < browseSel ? from : browseSel) - 1;
	if (lo < s.top) {
		lo = s.top;
	}
	const int hi = from < browseSel ? browseSel : from;
	paintListRows(s, l.visible, lo, hi);
	if (l.windowed) {
		paintListStrip(s);
	}
	return true;
}

void drawBrowse()
{
	const standalone::State st = standalone::state();

	Slot &s = browseBody;
	s.used = true;
	s.x = 0;
	s.y = BROWSE_STRIP_H;
	s.w = ui::W;
	s.h = (int16_t)(ui::BODY_H - BROWSE_STRIP_H);
	s.rowCount = 0;
	s.lineCount = 0;
	s.segCount = 0;
	s.caption[0] = '\0';
	s.badge[0] = '\0';
	s.label[0] = '\0';
	s.iconGutter = false;
	s.total = 0;
	s.first = 0;

	if (!browseOpen) {
		s.kind = KIND_LIST;
		buildTrendingRows(s, st);
		// The body is built before the strip is drawn, because what the strip should say depends on
		// whether the body found anything to say for itself.
		drawBrowseStrip(st, s.rowCount > 0);
		drawList(s);
		rememberListFrame(st);
		return;
	}

	refreshBrowseToken();
	drawBrowseStrip(st, true);
	if (browseFacet == 0) {
		buildOverview(s);
		drawDetail(s);
		return;
	}
	s.kind = KIND_LIST;
	// No cursor on a facet. Nothing in a holder list opens, and a cursor is a promise that it does —
	// the host draws these with no `selected` for the same reason. Up and down still move the
	// window, which `drawList` clamps for us.
	s.selected = -1;
	if (browseFacet == 1) {
		buildHolders(s);
	} else {
		buildActivity(s);
	}
	s.total = (int16_t)s.rowCount;
	s.first = 0;
	drawList(s);
}

bool introShowing()
{
	return standaloneIntroUntil != 0 && millis() < standaloneIntroUntil;
}

void draw()
{
	// Taken here whatever this paint turns out to be, so a cursor move overtaken by any other reason
	// to paint is painted in full.
	const int movedFrom = cursorMovedFrom;
	cursorMovedFrom = -1;

	// Not gated on there being data. The browse screen explains itself: no key, no network,
	// joining, fetching, failed, each with its own sentence, and a unit with nothing to show has
	// more need of that screen than a unit with eight tokens on it.
	if (introShowing()) {
		listFrame.valid = false;
		drawStandaloneIntro();
	} else if (movedFrom < 0 || !drawCursorMove(movedFrom)) {
		listFrame.valid = false;
		drawBrowse();
	}
}

// -------------------------------------------------------------------- view

void enter()
{
	// The intro is once per boot (standaloneIntroShown is not reset here), so reopening Anchor from
	// the menu goes straight to the list somebody was reading.
	standaloneIntroUntil = 0;
	cursorMovedFrom = -1;
	listFrame.valid = false;
	// palette[] was filled before main ran, from flint's defaults, so without this the screen drew
	// in coral while the menu around it wore Anchor's brand.
	syncPaletteToChrome();
	// Back at the trending list, on its first row. Somebody who left this view and came back is
	// starting again; a facet of a token they opened five minutes ago is not where they left off,
	// it is a screen they have to work out.
	browseOpen = false;
	browseFromSnapshot = false;
	browseSel = 0;
	browseFacet = 0;
	browseReset();
	standalone::enter();
}

void leave()
{
	standalone::leave();
}

void tick()
{
	const uint32_t now = millis();
	// The intro is the first thing a stranger sees, so it runs the moment this view opens rather
	// than waiting for data to arrive. It used to wait for `hasData()`, which meant a unit with no
	// key or no network never showed it at all, the one case where somebody most needs to be told
	// what they are holding. The fetch below starts under it, so the list is often already there
	// when it ends.
	if (!standaloneIntroShown) {
		standaloneIntroShown = true;
		standaloneIntroUntil = now + STANDALONE_INTRO_MS;
		view::repaint();
	}
	// standalone::tick() rate-limits its own network attempts, so calling it every tick costs
	// nothing on the calls that do not fetch.
	standalone::tick();
	// A repaint when something actually changed, and not on the clock ticks in between: a redraw
	// nobody can see a difference in is a flash bought for nothing. The status is in that list
	// because it is drawn; a screen that said "joining the saved network" after it had joined would
	// be a worse lie than a blank one.
	const standalone::State st = standalone::state();
	// Evaluated before the comparison chain so it records every change, not only the ones no
	// earlier condition already caught.
	const bool ageChanged = ageLabelChanged();
	if (standalone::tokenCount != lastStandaloneCount || st.status != lastStandaloneStatus ||
	    st.reason != lastStandaloneReason || standalone::detail().holderCount != lastHolderCount ||
	    standalone::detail().eventCount != lastEventCount ||
	    standalone::detail().holders.reason != lastHoldersReason ||
	    standalone::detail().activity.reason != lastActivityReason || ageChanged) {
		lastStandaloneCount = standalone::tokenCount;
		lastStandaloneStatus = st.status;
		lastStandaloneReason = st.reason;
		lastHolderCount = standalone::detail().holderCount;
		lastEventCount = standalone::detail().eventCount;
		lastHoldersReason = standalone::detail().holders.reason;
		lastActivityReason = standalone::detail().activity.reason;
		view::repaint();
	}
	// Nothing else asks for a repaint on a plain clock tick, so the intro's own end needs its own
	// one-shot: past the deadline, draw()'s guard reads standaloneIntroUntil == 0 as "not in the
	// intro any more" the same way it reads it before the intro has ever started.
	if (standaloneIntroUntil != 0 && now >= standaloneIntroUntil) {
		standaloneIntroUntil = 0;
		view::repaint();
	}
}

// Browsing.
//
// The mapping mirrors `handle`'s in apps/streamdeck/src/panel.ts as closely as this keyboard allows: enter
// opens the selected row and, on an open one, backs out of it; tab and the left and right arrows
// step the facet and wrap; up and down move. What it cannot mirror is escape — see the note above
// `browseReset` — so backspace backs out, and fn with the backtick (the only escape this keyboard
// can type without leaving the view) does the same.
bool browseKey(const view::Key &k)
{
	const int rows = (int)listCount();

	if (k.enter) {
		if (browseOpen) {
			browseOpen = false;
			standalone::closeDetail();
		} else if (rows > 0 && browseSel < rows) {
			browseToken = listRow((size_t)browseSel);
			browseFromSnapshot = snapshotShown();
			if (browseFromSnapshot) {
				// A snapshot row opens on what the snapshot holds and asks the network nothing.
				browseTokenDated = false;
			} else {
				browseTokenDated = standalone::listFetchedAt(browseTokenAt);
				// Asked for here, fetched in `standalone::tick()` once the key is back up: a fetch
				// started under a held key is a fetch that eats the next keypress, which is flint's
				// own rule and the reason this only ever records the intent.
				standalone::openDetail((size_t)browseSel);
			}
			browseOpen = true;
			browseFacet = 0;
		}
		browseReset();
		view::repaint();
		return true;
	}

	if (k.del || (k.fn && k.ch == '`')) {
		if (!browseOpen) {
			return false;  // nothing open: let flint have it, so the unit is never stuck here
		}
		browseOpen = false;
		standalone::closeDetail();
		browseReset();
		view::repaint();
		return true;
	}

	if (browseOpen && (k.tab || k.left || k.right)) {
		const int step = (k.tab && k.shift) || k.left ? -1 : 1;
		browseFacet = (browseFacet + step + BROWSE_FACET_COUNT) % BROWSE_FACET_COUNT;
		browseReset();
		view::repaint();
		return true;
	}

	if (k.up || k.down) {
		const int step = k.up ? -1 : 1;
		if (browseOpen) {
			// A facet has no cursor, so the arrows move the window itself. `drawList` clamps it to
			// the rows that exist, which is the same clamp it applies to a host-fed list.
			browseBody.top = (int16_t)(browseBody.top + step);
			if (browseBody.top < 0) {
				browseBody.top = 0;
			}
		} else if (rows > 0) {
			// Only the cursor moved, so draw() may repaint just the rows it crossed. The first
			// position since the last paint is kept, in case two presses land before one.
			if (cursorMovedFrom < 0) {
				cursorMovedFrom = browseSel;
			}
			browseSel = (browseSel + step + rows) % rows;
		}
		view::repaint();
		return true;
	}
	return false;
}

bool key(const view::Key &k)
{
	// Any key ends the intro, and does only that: the press that dismisses a card is not also a
	// press on the list under it.
	if (introShowing()) {
		standaloneIntroUntil = 0;
		view::repaint();
		return true;
	}
	// Anything the browse mode does not use goes back to flint.
	return browseKey(k);
}

const view::View kAnchor = {
    .name = "Anchor",
    // The status bar names where the numbers came from.
    .source = "ANCHOR",
    // First in the menu. Written out rather than named in view.h, because a
    // view adds itself and never edits the spine.
    .order = 5,
    // An app pack has no id in flint's generated atlas, so it carries its own
    // bitmap. art.h is generated by flint's own icon tool: see ../README.md.
    .art = &anchorart::ANCHOR,
    .enter = enter,
    .leave = leave,
    .draw = draw,
    .tick = tick,
    .key = key,
};

}  // namespace

VIEW_REGISTER(kAnchor);

/*
 * Anchor's own colours, for everything on the unit that is not this view.
 *
 * Taken from the mark in `site/brand/favicon.svg`: #06131a ground, #5fd4e4 accent, #0d6b80 for the
 * quieter structural tones, #f7fafb ink. The same scheme the site and the tray icon wear.
 *
 * Set once at boot, before any view opens, so a unit that boots into the menu wears Anchor's brand
 * rather than flint's coral-on-black. The values are the `--cardputer-*` tokens in theme/tokens.css,
 * generated into brand_palette.h by scripts/device-theme.ts.
 */
void applyBrandPalette()
{
	// 0xRRGGBB from brand_palette.h, packed the way flint draws.
	constexpr auto pack = [](uint32_t c) {
		return ui::rgb565((c >> 16) & 0xff, (c >> 8) & 0xff, c & 0xff);
	};
	ui::Palette brand;
	brand.bg = pack(brand_palette::bg);
	brand.fg = pack(brand_palette::fg);
	brand.dim = pack(brand_palette::dim);
	brand.rule = pack(brand_palette::rule);
	brand.bar = pack(brand_palette::bar);
	brand.panel = pack(brand_palette::panel);
	brand.accent = pack(brand_palette::accent);
	brand.good = pack(brand_palette::good);
	brand.warn = pack(brand_palette::warn);
	brand.bad = pack(brand_palette::bad);
	ui::setPalette(brand);
}

// flint calls this once at boot, after every view has registered and before the first one opens.
// The banner names the build, so `pio device monitor` says what is flashed.
void view::appBegin()
{
	applyBrandPalette();
	Serial.printf("app: %s\n", FIRMWARE);
}
