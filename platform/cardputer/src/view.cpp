#include "view.h"

#include <math.h>
#include <string.h>

#include <new>
#include <vector>

#include "profile.h"
#include "store.h"
#include "ui.h"
#include "version.h"

namespace view {

namespace {

// The menu is a carousel: one card in the middle, its neighbours leaning in
// from both sides, and the strip slides when the selection moves.
//
// A grid of eight fits on 240x135 and reads fine, which is what this was. What
// it could not do is say that there is more: the tenth view sat on a second
// page nobody had a reason to look for. One card at a time shows less at a
// glance and is far clearer about which way the rest of them live.
constexpr int STRIP_H = 84;     // the part that moves, and the sprite over it
constexpr int CARD_BIG = 80;    // the one in the middle
constexpr int CARD_SMALL = 52;  // the ones leaning in
constexpr int CARD_MID_Y = 44;  // every card is centred on this row
constexpr int SPACING = 70;     // between the middles of two cards
constexpr int SOURCE_Y = 92;    // under the strip: which source it reads
constexpr int FOOT_Y = 114;     // and the row of hints and dots
constexpr uint32_t STATUS_MS = 2000;
constexpr const char *SELECTED_KEY = "sys.view";

// What the menu and the status bar call the system. An app pack renames it from appBegin.
const char *homeName = "flint " FW_VERSION;

// A build with this many views or fewer gets tiles instead of the carousel: every one of them on
// screen at once, two by two, which is the layout a touch panel beside it uses for the same places.
constexpr int GRID_MAX = 4;
constexpr int GRID_COLS = 2;
constexpr int TILE_MARGIN = 3;
constexpr int TILE_GAP = 4;
constexpr int TILE_W = (ui::W - TILE_MARGIN * 2 - TILE_GAP) / GRID_COLS;  // 115
constexpr int TILE_H = 41;
constexpr int TILE_TOP = ui::TITLE_H + 3;

// How much of the remaining distance the strip closes each frame. A constant
// fraction is an ease out for free: fast off the mark, slow into the detent.
constexpr float EASE = 0.42f;
constexpr float SETTLED = 0.02f;
constexpr uint32_t FRAME_MS = 8;
constexpr int SKIM = 3;  // up and down take three cards at a time

// Registration runs before setup, so the list lives inside the function and is
// built on first use rather than at static init time.
std::vector<const View *> &registry()
{
	static std::vector<const View *> views;
	return views;
}

// Every view that registered, including the ones the profile keeps out of the menu, for find().
std::vector<const View *> &catalog()
{
	static std::vector<const View *> views;
	return views;
}

int activeIndex = -1;  // -1 is the menu
int selected = 0;
bool dirty = true;

// Where the strip actually is, in cards, while it catches up with selected.
float position = 0.0f;
uint32_t framedAt = 0;
int textFor = -1;  // which card the rows under the strip are describing

// The strip is drawn here and pushed in one write. Cards drawn straight onto
// the panel tear and flicker, because the panel shows a frame while it is
// still being built, and a slide is exactly when that shows: the unit reports
// 23ms to draw one that way. 240x84 at 16 bits is 40KB, taken when the menu
// opens and given back when a view does, which a unit with 271KB of largest
// block and 183KB of low water under TLS can spare. Without it the menu still
// works: it steps to the next card rather than sliding.
M5Canvas *strip = nullptr;

uint32_t statusDrawn = 0;
char noteText[32] = {0};
uint32_t noteUntil = 0;

const char *sourceName()
{
	const View *v = active();
	return v == nullptr ? homeName : v->source;
}

void drawStatus()
{
	const bool showNote = noteText[0] != '\0' && (int32_t)(millis() - noteUntil) < 0;
	ui::statusBar(sourceName(), showNote ? noteText : nullptr);
	statusDrawn = millis();
}

// Which card an index means once the strip is allowed to run past its own
// ends. `position` and `selected` are free to walk off either side; this is
// what turns that back into a view.
int wrapIndex(int i)
{
	const int total = count();
	if (total <= 0) {
		return 0;
	}
	return ((i % total) + total) % total;
}

// Two colors, some of the way between. Everything on a card that is neither
// in the middle nor out at the edge is drawn with this, so a card arriving
// takes on its colour as it comes rather than at the moment it lands.
uint16_t mix(uint16_t a, uint16_t b, float t)
{
	if (t <= 0.0f) {
		return a;
	}
	if (t >= 1.0f) {
		return b;
	}
	const int ar = (a >> 11) & 0x1F;
	const int ag = (a >> 5) & 0x3F;
	const int ab = a & 0x1F;
	const int br = (b >> 11) & 0x1F;
	const int bg = (b >> 5) & 0x3F;
	const int bb = b & 0x1F;
	const int r = ar + (int)lroundf((float)(br - ar) * t);
	const int g = ag + (int)lroundf((float)(bg - ag) * t);
	const int bl = ab + (int)lroundf((float)(bb - ab) * t);
	return (uint16_t)((r << 11) | (g << 5) | bl);
}

// One card, `away` cards from the middle. Everything about it comes off that
// number: how big it is, where it sits, and how far its colours have travelled
// between the card in the middle and the ones leaning in.
void drawCard(lgfx::LovyanGFX &g, int i, float away)
{
	const View *v = at(i);
	if (v == nullptr) {
		return;
	}
	const float d = fabsf(away);
	const float t = d > 1.0f ? 1.0f : d;

	const int size = CARD_BIG - (int)lroundf((float)(CARD_BIG - CARD_SMALL) * t);
	const int cx = ui::W / 2 + (int)lroundf(away * (float)SPACING);
	const int x = cx - size / 2;
	const int y = CARD_MID_Y - size / 2;
	if (x + size < 0 || x > ui::W) {
		return;
	}

	const uint16_t fill = mix(ui::CORAL, ui::PANEL, t);
	g.fillRoundRect(x, y, size, size, 5, fill);
	if (t > 0.4f) {
		g.drawRoundRect(x, y, size, size, 5, ui::RULE);
	}

	const uint16_t ink = mix(ui::BG, ui::CORAL, t);
	// An app from outside this tree brings its own art, because it has no id
	// in the generated atlas. Either way the card draws one bitmap.
	const icons::Icon *art = v->art;
	if (art == nullptr && v->icon < icons::COUNT) {
		art = &icons::ALL[v->icon];
	}
	if (art != nullptr && art->data != nullptr) {
		// High in the card while it is big enough to carry a name under the
		// icon, centred once it is not.
		const int top = t < 0.5f ? y + 12 : y + (size - art->height) / 2;
		g.drawBitmap(cx - art->width / 2, top, art->data, art->width, art->height, ink);
	}

	// The badge is the key that opens it: 1 to 9, then 0 for the tenth.
	if (i < 10) {
		char badge[3];
		snprintf(badge, sizeof(badge), "%d", (i + 1) % 10);
		g.setFont(&fonts::Font0);
		g.setTextColor(mix(ui::BG, ui::RULE, t), fill);
		g.setTextDatum(textdatum_t::top_left);
		g.drawString(badge, x + 5, y + 4);
	}

	// The name only fits on the card in the middle, so it arrives with it.
	if (t < 0.5f) {
		g.setFont(&fonts::Font2);
		g.setTextColor(mix(ui::BG, fill, t * 2.0f), fill);
		g.setTextDatum(textdatum_t::top_center);
		g.drawString(v->name, cx, y + 50);
	}
}

// Neighbours first, so the card in the middle keeps its edges. The strip runs
// round: past the last card the first one is already leaning in, which is the
// whole reason to draw more slots than fit on screen at once.
void paintStrip(lgfx::LovyanGFX &g)
{
	const int total = count();
	// The number of slots is the thing to vary, not whether the strip runs
	// round. It was four always, with wrapping switched off below four views
	// because a fourth slot would draw the same card twice in one frame. That
	// much is true, and turning off the wrap was the wrong half to give up:
	// `selected` and `position` wrap regardless, so a three view build moved the
	// selection past the last card and left the strip sitting at the end with
	// the wrong card in the middle. An Anchor unit carries Anchor, Maze and
	// Calm, which is exactly three, and that is what made it visible.
	//
	// So draw as many slots as there are cards, up to four. Three views get
	// three slots and wrap correctly. Two or one still stop at the ends,
	// because a strip that runs round with one card on it is a card that never
	// moves.
	const int slots = total >= 4 ? 4 : total;
	const bool round = total >= 3;
	const int first = (int)floorf(position) - 1;
	g.fillRect(0, 0, ui::W, STRIP_H, ui::BG);
	for (int pass = 0; pass < 2; pass++) {
		for (int i = first; i < first + slots; i++) {
			if (!round && (i < 0 || i >= total)) {
				continue;
			}
			const float away = (float)i - position;
			const bool near = fabsf(away) < 0.5f;
			if (near == (pass == 1)) {
				drawCard(g, wrapIndex(i), away);
			}
		}
	}
}

// Under the strip: what the card in the middle reads, and where it sits in the
// list. Redrawn only when that card changes, so a slide does not rewrite it
// fifteen times on the way past.
void drawRows(int i)
{
	const View *v = at(i);
	if (v == nullptr) {
		return;
	}
	const int total = count();
	M5GFX &g = ui::gfx();

	g.startWrite();
	g.fillRect(0, STRIP_H, ui::W, ui::BODY_H - STRIP_H, ui::BG);
	g.setFont(&fonts::Font0);
	g.setTextColor(ui::DIM, ui::BG);
	g.setTextDatum(textdatum_t::top_center);
	g.drawString(v->source, ui::W / 2, SOURCE_Y);

	g.setTextDatum(textdatum_t::top_left);
	ui::text("[ok] opens", 4, FOOT_Y, ui::DIM);
	g.setTextDatum(textdatum_t::top_right);
	ui::text("[esc] backs out", ui::W - 4, FOOT_Y, ui::DIM, textdatum_t::top_right);

	// One dot a view, which is the only thing on screen that says how many
	// there are. Past twenty they would run into the hints, and a count of
	// that many needs a different menu rather than smaller dots.
	if (total <= 20) {
		const int pitch = 6;
		const int left = ui::W / 2 - (total - 1) * pitch / 2;
		for (int n = 0; n < total; n++) {
			const int x = left + n * pitch;
			if (n == i) {
				g.fillRect(x - 1, FOOT_Y + 2, 3, 3, ui::CORAL);
			} else {
				g.fillRect(x, FOOT_Y + 3, 1, 1, ui::RULE);
			}
		}
	}
	g.endWrite();
}

void openStrip()
{
	if (strip != nullptr) {
		return;
	}
	strip = new (std::nothrow) M5Canvas(&ui::gfx());
	if (strip == nullptr) {
		return;
	}
	strip->setColorDepth(16);
	if (strip->createSprite(ui::W, STRIP_H) == nullptr) {
		delete strip;
		strip = nullptr;
		// Once. The menu asks again on every move, and a line a frame would
		// bury whatever the monitor was being read for.
		static bool said = false;
		if (!said) {
			said = true;
			Serial.println("menu: no sprite, the strip steps instead of sliding");
		}
	}
}

void closeStrip()
{
	if (strip == nullptr) {
		return;
	}
	strip->deleteSprite();
	delete strip;
	strip = nullptr;
}

// One frame of the slide. `force` is a repaint asking for a frame whether or
// not anything moved.
void menuFrame(bool force)
{
	const uint32_t now = millis();
	if (!force && now - framedAt < FRAME_MS) {
		return;
	}
	const float target = (float)selected;
	const bool moving = fabsf(target - position) > SETTLED;
	if (!moving && !force) {
		return;
	}
	// Without the sprite there is nothing to animate into, and a slide drawn
	// straight onto the panel is a flicker per frame. Better to arrive.
	//
	// This snap has to happen AFTER the check above, not before it. Before it,
	// it set position to target and so made `moving` false on the very pass
	// that was meant to carry the move, and the function returned without
	// painting anything. `selected` still moved, so the card under the cursor
	// was not the card on screen: pressing enter opened something the panel
	// had never shown, and the wrap past the last card looked like the menu
	// had frozen. The sprite is 42KB and network apps need that memory for TLS,
	// so failing to get it is an ordinary Tuesday on the unit rather than a
	// corner.
	if (strip == nullptr) {
		position = target;
	}
	framedAt = now;

	position += (target - position) * EASE;
	if (fabsf(target - position) <= SETTLED) {
		position = target;
	}

	if (strip != nullptr) {
		paintStrip(*strip);
		strip->pushSprite(0, 0);
	} else {
		paintStrip(ui::gfx());
	}

	const int nearest = wrapIndex((int)lroundf(position));
	if (nearest != textFor) {
		textFor = nearest;
		drawRows(nearest);
	}

	// Once it has landed, bring both numbers back inside the list. They only
	// ever leave it by one lap, and doing this at rest is what keeps the slide
	// itself free to run off the end.
	if (position == target && (selected < 0 || selected >= count())) {
		const int fixed = wrapIndex(selected);
		position += (float)(fixed - selected);
		selected = fixed;
	}
}

bool gridMenu()
{
	return count() > 0 && count() <= GRID_MAX;
}

// One tile of the grid. The selected one is the accent with dark ink, the one thing on the screen
// that enter will open; the rest sit on the panel colour with the accent only in their icon.
void drawTile(int i)
{
	const View *v = at(i);
	if (v == nullptr) {
		return;
	}
	M5GFX &g = ui::gfx();
	const int x = TILE_MARGIN + (i % GRID_COLS) * (TILE_W + TILE_GAP);
	const int y = TILE_TOP + (i / GRID_COLS) * (TILE_H + TILE_GAP);
	const bool on = i == selected;
	const uint16_t fill = on ? ui::CORAL : ui::PANEL;
	const uint16_t ink = on ? ui::BG : ui::FG;
	g.startWrite();
	g.fillRect(x - 1, y - 1, TILE_W + 2, TILE_H + 2, ui::BG);
	g.fillRoundRect(x, y, TILE_W, TILE_H, 5, fill);
	if (!on) {
		g.drawRoundRect(x, y, TILE_W, TILE_H, 5, ui::RULE);
	}
	const icons::Icon *art = v->art;
	if (art == nullptr && v->icon < icons::COUNT) {
		art = &icons::ALL[v->icon];
	}
	int textX = x + 8;
	if (art != nullptr && art->data != nullptr) {
		g.drawBitmap(x + 6, y + (TILE_H - art->height) / 2, art->data, art->width, art->height,
		             on ? ui::BG : ui::CORAL);
		textX = x + 6 + art->width + 7;
	}
	g.setFont(&fonts::Font2);
	ui::clip(v->name, textX, y + TILE_H / 2, x + TILE_W - 14 - textX, ink, fill,
	         textdatum_t::middle_left);
	// The key that opens it, in the corner, the way a keycap sits on a key.
	if (i < 9) {
		char badge[2] = {(char)('1' + i), 0};
		g.setFont(&fonts::Font0);
		ui::clip(badge, x + TILE_W - 5, y + 4, 8, on ? ui::BG : ui::DIM, fill,
		         textdatum_t::top_right);
	}
	g.endWrite();
}

// The line under the tiles: what the selected place is for, and the one thing to press.
void drawGridHint()
{
	const View *v = at(selected);
	ui::hint(v != nullptr && v->hint != nullptr ? v->hint : "", "[ok] opens");
}

void drawGrid()
{
	ui::clearBody();
	ui::header(homeName);
	for (int i = 0; i < count(); i++) {
		drawTile(i);
	}
	drawGridHint();
}

void drawMenu()
{
	ui::clearBody();
	if (count() == 0) {
		ui::message("no views", "nothing registered");
		return;
	}
	if (gridMenu()) {
		closeStrip();
		drawGrid();
		return;
	}
	openStrip();
	textFor = -1;
	menuFrame(true);
}

void drawActive()
{
	const View *v = active();
	if (v == nullptr) {
		drawMenu();
		return;
	}
	if (v->draw != nullptr) {
		v->draw();
	} else {
		ui::message(v->name, "nothing to draw yet");
	}
}

// What was down last pass, so a key counts once when it arrives rather than
// every pass it stays down. The keyboard hands over every key currently held,
// in the order they went down, and the count is what changes when one of them
// is let go: letting go of the second of two overlapping keys reads as a fresh
// press of the first, and reading the front of the list means the older key is
// the one that answers. Arrows tapped fast enough to overlap, which is what
// tapping fast means on a thumb keyboard, then step twice and sometimes the
// wrong way. Codes are the character, or one of these for the keys that have
// no character of their own.
constexpr uint8_t HELD_MAX = 8;
constexpr uint8_t CODE_ENTER = 0x80;
constexpr uint8_t CODE_DEL = 0x81;
constexpr uint8_t CODE_TAB = 0x82;

uint8_t held[HELD_MAX] = {0};
uint8_t heldCount = 0;

bool wasHeld(uint8_t code)
{
	for (uint8_t i = 0; i < heldCount; i++) {
		if (held[i] == code) {
			return true;
		}
	}
	return false;
}

bool readKey(Key &out)
{
	const Keyboard_Class::KeysState &st = M5Cardputer.Keyboard.keysState();

	uint8_t down[HELD_MAX];
	uint8_t downCount = 0;
	if (st.enter) {
		down[downCount++] = CODE_ENTER;
	}
	if (st.del) {
		down[downCount++] = CODE_DEL;
	}
	if (st.tab) {
		down[downCount++] = CODE_TAB;
	}
	for (const char c : st.word) {
		if (downCount >= HELD_MAX) {
			break;
		}
		down[downCount++] = (uint8_t)c;
	}

	// One key a pass. A second one that arrived on the same scan is kept out of
	// held so it reads as new next pass, which delays it 5ms rather than losing
	// it. Modifiers are not in here: they are a state a key is pressed in.
	uint8_t fired = 0;
	uint8_t keep[HELD_MAX];
	uint8_t keepCount = 0;
	for (uint8_t i = 0; i < downCount; i++) {
		if (!wasHeld(down[i])) {
			if (fired != 0) {
				continue;
			}
			fired = down[i];
		}
		keep[keepCount++] = down[i];
	}
	heldCount = keepCount;
	for (uint8_t i = 0; i < keepCount; i++) {
		held[i] = keep[i];
	}

	if (fired == 0) {
		return false;
	}

	out.enter = fired == CODE_ENTER;
	out.del = fired == CODE_DEL;
	out.tab = fired == CODE_TAB;
	out.ch = fired < 0x80 ? (char)fired : 0;
	out.space = out.ch == ' ';
	out.fn = st.fn;
	out.shift = st.shift;
	out.ctrl = st.ctrl;
	out.opt = st.opt;
	out.alt = st.alt;

	switch (out.ch) {
		case ';':
			out.up = true;
			break;
		case '.':
			out.down = true;
			break;
		case ',':
			out.left = true;
			break;
		case '/':
			out.right = true;
			break;
		default:
			break;
	}
	return true;
}

// Escape: the open view backs out of its own sub-screen if it has one open, otherwise the menu.
void escape()
{
	const View *v = active();
	if (v != nullptr && v->back != nullptr && v->back()) {
		return;
	}
	back();
}

// Arrows walk the grid and wrap, digits open, enter opens. Only the two tiles that changed and the
// hint under them are repainted, so moving does not flash the whole screen.
void gridKey(const Key &k)
{
	const int total = count();
	int next = selected;
	if (k.left) {
		next = (selected + total - 1) % total;
	} else if (k.right) {
		next = (selected + 1) % total;
	} else if (k.up || k.down) {
		next = selected + (k.up ? -GRID_COLS : GRID_COLS);
		if (next < 0 || next >= total) {
			next = (selected % GRID_COLS + (k.up ? GRID_COLS * ((total - 1) / GRID_COLS) : 0));
			if (next >= total) {
				next = selected;
			}
		}
	} else if (k.enter || k.space) {
		open(selected);
		return;
	} else if (k.ch >= '1' && k.ch <= '9') {
		const int i = k.ch - '1';
		if (i < total) {
			open(i);
		}
		return;
	} else {
		return;
	}
	if (next == selected) {
		return;
	}
	const int was = selected;
	selected = next;
	position = (float)next;
	drawTile(was);
	drawTile(next);
	drawGridHint();
}

void menuKey(const Key &k)
{
	const int total = count();
	if (total == 0) {
		return;
	}
	if (gridMenu()) {
		gridKey(k);
		return;
	}

	// It runs round. Stepping off the last card brings the first one in from
	// the same side it was already leaning in from, so the wrap costs nothing
	// to read: the strip never jumps, it just keeps going.
	int next = selected;
	if (k.left) {
		next--;
	} else if (k.right) {
		next++;
	} else if (k.up) {
		next -= SKIM;
	} else if (k.down) {
		next += SKIM;
	} else if (k.enter || k.space) {
		open(wrapIndex(selected));
		return;
	} else if (k.ch >= '0' && k.ch <= '9') {
		// The badge drawn on the card, which is why it stops at ten.
		const int i = k.ch == '0' ? 9 : k.ch - '1';
		if (i < total) {
			selected = i;
			open(i);
		}
		return;
	} else {
		return;
	}

	// Nothing is drawn here. The frame that follows carries the strip over,
	// which is what turns a keypress into a slide rather than a jump.
	selected = next;
}

}  // namespace

void add(const View *v)
{
	if (v == nullptr || v->name == nullptr) {
		return;
	}
	catalog().push_back(v);
	// A build can ship a subset of the apps. The view still compiles and still
	// works; this profile just does not carry it, so nothing downstream has to
	// know that a name is missing.
	if (!profile::enabled(v)) {
		return;
	}
	std::vector<const View *> &views = registry();
	auto slot = views.begin();
	while (slot != views.end() && (*slot)->order <= v->order) {
		++slot;
	}
	views.insert(slot, v);
}

int count()
{
	return (int)registry().size();
}

const View *at(int index)
{
	if (index < 0 || index >= count()) {
		return nullptr;
	}
	return registry()[index];
}

const View *find(const char *name)
{
	if (name == nullptr) {
		return nullptr;
	}
	for (const View *v : catalog()) {
		if (strcmp(v->name, name) == 0) {
			return v;
		}
	}
	return nullptr;
}

void setHome(const char *name)
{
	if (name != nullptr && name[0] != '\0') {
		homeName = name;
		statusDrawn = 0;
	}
}

const char *home()
{
	return homeName;
}

void begin()
{
	const int last = count() - 1;
	const int saved = store::getInt(SELECTED_KEY, 0);
	selected = last < 0 ? 0 : constrain(saved, 0, last);
	// The strip starts where it was left rather than sliding there on boot.
	position = (float)selected;
	activeIndex = -1;
	dirty = true;
	Serial.printf("view: %d views registered, profile %s\n", count(), profile::name());
	// An app pack's own setup, once every view has registered. The default
	// below does nothing, so a build with no app pack calls it and moves on.
	appBegin();
	// A profile with one app in it is an appliance, not a menu. Opening it here
	// costs the exit convention nothing: backtick still comes back out, to a
	// menu holding the one card.
	if (profile::single() && count() == 1) {
		open(0);
	}
}

void loop()
{
	Key k;
	if (readKey(k)) {
		// The exit convention. Taken before any view sees it, so no screen can
		// hold anyone. Fn and backtick together type the character instead,
		// which a passphrase is allowed to contain.
		if (k.ch == '`' && !k.fn) {
			escape();
		} else if (inMenu()) {
			menuKey(k);
		} else {
			const View *v = active();
			if (v != nullptr && v->key != nullptr) {
				v->key(k);
			}
		}
	}

	// On the stock firmware the G0 button on the top edge is home, so it is
	// home here too. It is also the way out if a key ever sticks.
	if (M5Cardputer.BtnA.wasPressed()) {
		escape();
	}

	const View *v = active();
	if (v != nullptr && v->tick != nullptr) {
		v->tick();
	}

	const bool wantsBar = v == nullptr || !v->fullScreen;
	if (dirty) {
		drawActive();
		dirty = false;
		if (wantsBar) {
			drawStatus();
		}
	} else {
		// The menu is the one screen that draws between repaints, because the
		// strip is somewhere between two cards and has to keep going.
		if (v == nullptr && !gridMenu()) {
			menuFrame(false);
		}
		if (wantsBar && millis() - statusDrawn > STATUS_MS) {
			drawStatus();
		}
	}
}

// The default app pack hook: nothing to start, because there is no pack. Weak,
// so a pack defining a real one replaces it at link time. See view.h.
__attribute__((weak)) void appBegin() {}

void open(int index)
{
	const View *next = at(index);
	if (next == nullptr) {
		return;
	}
	const View *current = active();
	if (current != nullptr && current->leave != nullptr) {
		current->leave();
	}

	activeIndex = index;
	selected = index;
	position = (float)index;
	// 42KB back to whoever needs it, which on this device is a TLS session.
	closeStrip();
	store::setInt(SELECTED_KEY, index);
	if (next->enter != nullptr) {
		next->enter();
	}
	repaint();
}

void back()
{
	if (inMenu()) {
		return;
	}
	const View *current = active();
	if (current != nullptr && current->leave != nullptr) {
		current->leave();
	}
	activeIndex = -1;
	repaint();
}

bool inMenu()
{
	return activeIndex < 0;
}

const View *active()
{
	return inMenu() ? nullptr : at(activeIndex);
}

void repaint()
{
	dirty = true;
}

void note(const char *text, uint32_t ms)
{
	if (text == nullptr) {
		noteText[0] = '\0';
	} else {
		snprintf(noteText, sizeof(noteText), "%s", text);
	}
	noteUntil = millis() + ms;
	statusDrawn = 0;
}

}  // namespace view
