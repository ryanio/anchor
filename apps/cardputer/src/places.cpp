#include <M5Cardputer.h>
#include <stdio.h>
#include <string.h>

#include "../../party/party_game.h"
#include "art.h"
#include "net.h"
#include "os.h"
#include "ui.h"
#include "version.h"
#include "view.h"

// The four places of Anchor OS on a Cardputer: Play, Market, Me and Settings, in the order and
// with the names in apps/shell/places.h, which the ESP32's home grid reads too. They are the only
// views in the menu (FLINT_PROFILE_VIEWS in platformio.ini), so flint's launcher draws them as its
// 2x2 grid and `1` to `4` open them. Market is the trending browser in anchor.cpp; the other three
// are here. See docs/os.md for the spec and docs/devices-cardputer.md for what each one does.
//
// Play and Settings are lists. An item that is a whole view of its own (Party, Floor Guess,
// Reflex, Maze, Wi-Fi) is found by name with view::find and hosted here: its hooks run inside the
// place, so escape comes back to the list it was opened from rather than to the launcher.

void applyBrandPalette();  // anchor.cpp

namespace {

using shell::Place;
using shell::placeInfo;

// Both launchers key the places by position, so the table's keys must be its positions.
static_assert(shell::PLACES[0].key == '1' && shell::PLACES[1].key == '2' &&
                  shell::PLACES[2].key == '3' && shell::PLACES[3].key == '4',
              "flint's launcher opens the Nth view with key N");

// ------------------------------------------------------------------------- a hosted view

struct Host {
	const view::View *child = nullptr;

	void open(const view::View *v)
	{
		if (v == nullptr) {
			return;
		}
		child = v;
		if (child->enter != nullptr) {
			child->enter();
		}
		view::repaint();
	}

	void close()
	{
		if (child != nullptr && child->leave != nullptr) {
			child->leave();
		}
		child = nullptr;
		view::repaint();
	}

	// Escape: the child backs out of its own sub-screen first, then out of the child.
	bool back()
	{
		if (child == nullptr) {
			return false;
		}
		if (child->back != nullptr && child->back()) {
			return true;
		}
		close();
		return true;
	}
};

// A list's cursor: arrows move it and wrap, a digit picks that row.
int moveCursor(int cursor, int count, const view::Key &k)
{
	if (count <= 0) {
		return 0;
	}
	if (k.up) {
		return (cursor + count - 1) % count;
	}
	if (k.down) {
		return (cursor + 1) % count;
	}
	return cursor;
}

int digitRow(const view::Key &k, int count)
{
	if (k.ch >= '1' && k.ch <= '9' && k.ch - '1' < count) {
		return k.ch - '1';
	}
	return -1;
}

// -------------------------------------------------------------------------------- Play

struct Game {
	const char *view;  // the hosted view's .name, and the row's label
	const char *what;  // the reading at the row's right end
};

// Small games that work with no internet. Party and Floor Guess use the dated deck when offline.
// Copying reflex.cpp and adding its name here is how a new game gets onto the unit
// (apps/cardputer/README.md).
constexpr Game GAMES[] = {
    {"Party", "host, join, practice"},
    {"Floor Guess", "higher or lower"},
    {"Reflex", "how fast are you"},
    {"Maze", "tilt to roll"},
};
constexpr int GAME_MAX = sizeof(GAMES) / sizeof(GAMES[0]);

const view::View *games[GAME_MAX];
int gameCount = 0;
int playCursor = 0;
Host play;

void findGames()
{
	gameCount = 0;
	for (const Game &g : GAMES) {
		const view::View *v = view::find(g.view);
		if (v != nullptr) {
			games[gameCount++] = v;
		}
	}
}

const char *gameWhat(const view::View *v)
{
	for (const Game &g : GAMES) {
		if (strcmp(g.view, v->name) == 0) {
			return g.what;
		}
	}
	return "";
}

void playDraw()
{
	if (play.child != nullptr) {
		play.child->draw();
		return;
	}
	ui::clearBody();
	char right[24];
	snprintf(right, sizeof(right), "%d games", gameCount);
	ui::header(placeInfo(Place::Play).name, right);
	for (int i = 0; i < gameCount; i++) {
		os::menuRow(i, games[i]->name, gameWhat(games[i]), i == playCursor, ui::DIM);
	}
	ui::hint("[ok] opens", "[esc] back");
}

void playEnter()
{
	findGames();
	play.child = nullptr;
	if (playCursor >= gameCount) {
		playCursor = 0;
	}
}

void playLeave()
{
	play.close();
}

void playTick()
{
	if (play.child != nullptr && play.child->tick != nullptr) {
		play.child->tick();
	}
}

bool playKey(const view::Key &k)
{
	if (play.child != nullptr) {
		return play.child->key != nullptr && play.child->key(k);
	}
	const int digit = digitRow(k, gameCount);
	if (digit >= 0 || k.enter || k.space || k.right) {
		if (digit >= 0) {
			playCursor = digit;
		}
		if (playCursor < gameCount) {
			os::tap();
			play.open(games[playCursor]);
		}
		return true;
	}
	const int next = moveCursor(playCursor, gameCount, k);
	if (next != playCursor) {
		const int was = playCursor;
		playCursor = next;
		os::menuRow(was, games[was]->name, gameWhat(games[was]), false, ui::DIM);
		os::menuRow(next, games[next]->name, gameWhat(games[next]), true, ui::DIM);
		return true;
	}
	return false;
}

bool playBack()
{
	return play.back();
}

// ---------------------------------------------------------------------------------- Me

constexpr int FACE_X = 26;
constexpr int FACE_Y = 38;
constexpr int FACE_R = 16;

void statCell(int column, int row, const char *label, const char *value)
{
	M5GFX &g = ui::gfx();
	const int x = 4 + column * 120;
	const int y = 61 + row * 14;
	g.setFont(&fonts::Font0);
	ui::clip(label, x, y + 4, 70, ui::DIM, ui::BG, textdatum_t::top_left);
	g.setFont(&fonts::Font2);
	ui::clip(value, x + 112, y, 48, ui::FG, ui::BG, textdatum_t::top_right);
}

void meDraw()
{
	M5GFX &g = ui::gfx();
	ui::clearBody();
	ui::header(placeInfo(Place::Me).name, "scores on this unit");

	// The face: your name's colour, its initial, and the name beside it.
	const uint8_t a = os::avatar();
	const uint16_t colour = os::avatarColour(a);
	g.fillCircle(FACE_X, FACE_Y, FACE_R, colour);
	const char initial[2] = {os::name()[0], 0};
	g.setFont(&fonts::Font4);
	ui::clip(initial, FACE_X + 1, FACE_Y - 11, 24, ui::BG, colour, textdatum_t::top_center);
	ui::clip(os::name(), 52, 20, 120, ui::FG, ui::BG, textdatum_t::top_left);
	g.setFont(&fonts::Font0);
	ui::clip("your name in Party", 52, 45, 130, ui::DIM, ui::BG, textdatum_t::top_left);
	g.drawFastHLine(4, 57, ui::W - 8, ui::RULE);

	const shell::PlayerStats &s = os::stats();
	char value[16];
	snprintf(value, sizeof(value), "%lu", (unsigned long)s.points);
	statCell(0, 0, "Points", value);
	snprintf(value, sizeof(value), "%u", (unsigned)s.games);
	statCell(0, 1, "Games", value);
	snprintf(value, sizeof(value), "%u", (unsigned)s.wins);
	statCell(0, 2, "Wins", value);
	snprintf(value, sizeof(value), "%u", (unsigned)s.floorBest);
	statCell(1, 0, "Floor best", value);
	const int accuracy = shell::floorAccuracy(s);
	if (accuracy < 0) {
		snprintf(value, sizeof(value), "--");
	} else {
		snprintf(value, sizeof(value), "%d%%", accuracy);
	}
	statCell(1, 1, "Floor right", value);
	snprintf(value, sizeof(value), "%u", (unsigned)s.floorRounds);
	statCell(1, 2, "Floor cards", value);

	ui::hint("[<] [>] change name", "[esc] back");
}

bool meKey(const view::Key &k)
{
	if (k.left || k.right) {
		const uint8_t a = os::avatar();
		os::setAvatar((uint8_t)((a + (k.right ? 1 : party::AVATAR_COUNT - 1)) % party::AVATAR_COUNT));
		os::tap();
		view::repaint();
		return true;
	}
	return false;
}

// -------------------------------------------------------------------------------- Settings

enum class Setting : uint8_t { Wifi, Sound, Brightness, About, COUNT };
constexpr int SETTING_COUNT = (int)Setting::COUNT;

int settingsCursor = 0;
bool aboutOpen = false;
uint32_t aboutDrawn = 0;
Host settings;

const char *wifiReading(uint16_t &colour)
{
	if (net::online()) {
		colour = ui::GOOD;
		return net::ssid();
	}
	if (!net::haveCredentials()) {
		colour = ui::WARN;
		return "not set";
	}
	colour = ui::DIM;
	return shell::words::OFFLINE;
}

void settingRow(int i)
{
	uint16_t colour = ui::DIM;
	switch ((Setting)i) {
		case Setting::Wifi: {
			const char *reading = wifiReading(colour);
			os::menuRow(i, "Wi-Fi", reading, i == settingsCursor, colour);
			break;
		}
		case Setting::Sound:
			os::menuRow(i, "Sound", os::soundOn() ? "on" : "off", i == settingsCursor,
			            os::soundOn() ? ui::GOOD : ui::DIM);
			break;
		case Setting::Brightness:
			os::menuRow(i, "Brightness", os::brightnessName(os::brightness()), i == settingsCursor,
			            ui::DIM);
			break;
		default:
			os::menuRow(i, "About", "board, build, health", i == settingsCursor, ui::DIM);
			break;
	}
}

const char *settingsVerb()
{
	switch ((Setting)settingsCursor) {
		case Setting::Sound: return os::soundOn() ? "[ok] turns it off" : "[ok] turns it on";
		case Setting::Brightness: return "[ok] changes it";
		default: return "[ok] opens";
	}
}

void aboutRow(int row, const char *label, const char *value, uint16_t colour = ui::FG)
{
	M5GFX &g = ui::gfx();
	const int y = ui::TITLE_H + 2 + row * 15;
	g.setFont(&fonts::Font2);
	ui::clip(label, 4, y, 62, ui::DIM, ui::BG, textdatum_t::top_left);
	ui::clip(value, 68, y, ui::W - 72, colour, ui::BG, textdatum_t::top_left);
}

// The one screen that names the board and the build. Everything else just says Anchor.
void drawAbout()
{
	ui::clearBody();
	ui::header("About", shell::words::OS_NAME);
	char text[48];
	aboutRow(0, "Board", "M5Stack Cardputer ADV");
	snprintf(text, sizeof(text), "flint %s, %s", FW_VERSION, __DATE__);
	aboutRow(1, "Build", text);
#ifdef ARDUINO_ARCH_ESP32
	snprintf(text, sizeof(text), "%u KB free, psram %s", (unsigned)(ESP.getFreeHeap() / 1024),
	         psramFound() ? "yes" : "none");
#else
	snprintf(text, sizeof(text), "simulator");
#endif
	aboutRow(2, "Memory", text);
	uint16_t colour = ui::FG;
	const char *wifi = wifiReading(colour);
	aboutRow(3, "Wi-Fi", wifi, colour);
	const int level = M5.Power.getBatteryLevel();
	const uint32_t minutes = millis() / 60000;
	if (level < 0) {
		snprintf(text, sizeof(text), "--, up %lum", (unsigned long)minutes);
	} else {
		snprintf(text, sizeof(text), "%d%%, up %lum", level, (unsigned long)minutes);
	}
	aboutRow(4, "Battery", text);
	aboutRow(5, "Code", "github.com/ryanio/anchor");
	ui::hint("open source, no wallet here", "[esc] back");
	aboutDrawn = millis();
}

void settingsDraw()
{
	if (settings.child != nullptr) {
		settings.child->draw();
		return;
	}
	if (aboutOpen) {
		drawAbout();
		return;
	}
	ui::clearBody();
	ui::header(placeInfo(Place::Settings).name);
	for (int i = 0; i < SETTING_COUNT; i++) {
		settingRow(i);
	}
	ui::hint(settingsVerb(), "[esc] back");
}

void settingsEnter()
{
	settings.child = nullptr;
	aboutOpen = false;
}

void settingsLeave()
{
	settings.close();
	aboutOpen = false;
}

void settingsTick()
{
	if (settings.child != nullptr) {
		if (settings.child->tick != nullptr) {
			settings.child->tick();
		}
		return;
	}
	// Memory, Wi-Fi and battery move on their own.
	if (aboutOpen && millis() - aboutDrawn > 2000) {
		view::repaint();
	}
}

void settingsChoose()
{
	switch ((Setting)settingsCursor) {
		case Setting::Wifi:
			settings.open(view::find("Setup"));
			return;
		case Setting::Sound:
			os::setSound(!os::soundOn());
			os::tap();
			break;
		case Setting::Brightness:
			os::setBrightness((uint8_t)(os::brightness() + 1));
			os::tap();
			break;
		default:
			aboutOpen = true;
			break;
	}
	view::repaint();
}

bool settingsKey(const view::Key &k)
{
	if (settings.child != nullptr) {
		return settings.child->key != nullptr && settings.child->key(k);
	}
	if (aboutOpen) {
		return false;
	}
	const int digit = digitRow(k, SETTING_COUNT);
	if (digit >= 0 || k.enter || k.space || k.right) {
		if (digit >= 0) {
			settingsCursor = digit;
		}
		settingsChoose();
		return true;
	}
	const int next = moveCursor(settingsCursor, SETTING_COUNT, k);
	if (next != settingsCursor) {
		const int was = settingsCursor;
		settingsCursor = next;
		settingRow(was);
		settingRow(next);
		ui::hint(settingsVerb(), "[esc] back");
		return true;
	}
	return false;
}

bool settingsBack()
{
	if (settings.back()) {
		return true;
	}
	if (aboutOpen) {
		aboutOpen = false;
		view::repaint();
		return true;
	}
	return false;
}

// ---------------------------------------------------------------------------- the views

const view::View kPlay = {
    .name = shell::PLACES[0].name,
    .source = shell::words::OS_NAME,
    .order = 1,
    .hint = shell::PLACES[0].hint,
    .art = &anchorart::PLAY,
    .enter = playEnter,
    .leave = playLeave,
    .draw = playDraw,
    .tick = playTick,
    .key = playKey,
    .back = playBack,
};

const view::View kMe = {
    .name = shell::PLACES[2].name,
    .source = shell::words::OS_NAME,
    .order = 3,
    .hint = shell::PLACES[2].hint,
    .art = &anchorart::ME,
    .draw = meDraw,
    .tick = os::tickSound,
    .key = meKey,
};

const view::View kSettings = {
    .name = shell::PLACES[3].name,
    .source = shell::words::OS_NAME,
    .order = 4,
    .hint = shell::PLACES[3].hint,
    .icon = icons::SETTINGS,
    .enter = settingsEnter,
    .leave = settingsLeave,
    .draw = settingsDraw,
    .tick = settingsTick,
    .key = settingsKey,
    .back = settingsBack,
};

}  // namespace

VIEW_REGISTER(kPlay);
VIEW_REGISTER(kMe);
VIEW_REGISTER(kSettings);

// flint calls this once at boot, after every view has registered and before the first one opens.
void view::appBegin()
{
	applyBrandPalette();
	os::applySettings();
	view::setHome(shell::words::OS_NAME);
	Serial.printf("app: Anchor OS on flint %s, %d places\n", FW_VERSION, view::count());
}
