#include "pulse_me.h"

#include <Preferences.h>
#include <lvgl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../party/party_game.h"
#include "../../party/party_radio.h"
#include "../../shell/places.h"
#include "pulse_audio.h"
#include "pulse_design.h"
#include "pulse_face.h"
#include "pulse_settings.h"

namespace pulse_me {
namespace {

using namespace pulse_design;

/* Where Party has always kept the name, so it survives this firmware. */
constexpr const char *NAME_STORE = "party";
constexpr const char *NAME_KEY = "avatar";
/* `shell::STATS_KEY` is "me/stats": the namespace and the key. */
constexpr const char *STATS_STORE = "me";
constexpr const char *STATS_KEY = "stats";
/* Floor Guess's best streak before the shared stats existed. */
constexpr const char *FLOOR_STORE = "floor";
constexpr const char *FLOOR_BEST_KEY = "best";

bool loaded = false;
uint8_t current = 0;
shell::PlayerStats scores;

char hexDigit(uint8_t v)
{
	return v < 10 ? (char)('0' + v) : (char)('a' + v - 10);
}

int hexValue(char c)
{
	if (c >= '0' && c <= '9') return c - '0';
	if (c >= 'a' && c <= 'f') return c - 'a' + 10;
	if (c >= 'A' && c <= 'F') return c - 'A' + 10;
	return -1;
}

void saveStats()
{
	uint8_t bytes[shell::STATS_BYTES];
	shell::encodeStats(scores, bytes);
	char text[shell::STATS_BYTES * 2 + 1];
	for (size_t i = 0; i < shell::STATS_BYTES; i++) {
		text[2 * i] = hexDigit(bytes[i] >> 4);
		text[2 * i + 1] = hexDigit(bytes[i] & 0x0f);
	}
	text[shell::STATS_BYTES * 2] = '\0';
	Preferences prefs;
	prefs.begin(STATS_STORE, false);
	prefs.putString(STATS_KEY, text);
	prefs.end();
}

void load()
{
	if (loaded) return;
	loaded = true;

	Preferences prefs;
	prefs.begin(NAME_STORE, true);
	const String name = prefs.getString(NAME_KEY, "");
	prefs.end();
	current = name.length() > 0 ? (uint8_t)(atoi(name.c_str()) % party::AVATAR_COUNT)
	                            : party::defaultAvatar(party_radio::selfId());

	prefs.begin(STATS_STORE, true);
	const String hex = prefs.getString(STATS_KEY, "");
	prefs.end();
	uint8_t bytes[shell::STATS_BYTES] = {};
	bool read = hex.length() == shell::STATS_BYTES * 2;
	for (size_t i = 0; read && i < shell::STATS_BYTES; i++) {
		const int hi = hexValue(hex.c_str()[2 * i]);
		const int lo = hexValue(hex.c_str()[2 * i + 1]);
		read = hi >= 0 && lo >= 0;
		bytes[i] = (uint8_t)((hi << 4) | (lo & 0x0f));
	}
	if (!read || !shell::decodeStats(bytes, sizeof(bytes), scores)) scores = shell::PlayerStats{};

	/* Fold in Floor Guess's old best streak once; after that the stats are the only record. */
	prefs.begin(FLOOR_STORE, true);
	const int oldBest = atoi(prefs.getString(FLOOR_BEST_KEY, "0").c_str());
	prefs.end();
	if (oldBest > (int)scores.floorBest) {
		scores.floorBest = oldBest > 0xFFFF ? 0xFFFF : (uint16_t)oldBest;
		saveStats();
	}
	if (oldBest > 0) {
		prefs.begin(FLOOR_STORE, false);
		prefs.remove(FLOOR_BEST_KEY);
		prefs.end();
	}
}

/* ---------------------------------------------------------------------------------- the screen -- */

constexpr int32_t TILE_H = 120;
constexpr int32_t STATS_Y = CONTENT_Y + TILE_H + TOUCH_GAP; /* 236 */
constexpr int32_t STATS_H = CONTENT_BOTTOM - STATS_Y;       /* 192 */
constexpr int32_t CELL_W = SAFE_W / 2;
constexpr int32_t CELL_H = STATS_H / 2;

struct Screen {
	lv_obj_t *screen = nullptr;
	lv_obj_t *returnTo = nullptr;
	TileView name;
	TileView face;
	lv_obj_t *faceCanvas = nullptr;
	lv_obj_t *value[4] = {nullptr, nullptr, nullptr, nullptr};
} view;

void refresh()
{
	if (view.screen == nullptr) return;
	setTextIfChanged(view.name.name, name());
	setTextIfChanged(view.face.name, pulse_face::name(pulse_settings::face()));
	if (view.faceCanvas != nullptr) {
		pulse_face::paint(view.faceCanvas, pulse_settings::face(), pulse_face::Pose{}, colour::raised);
	}
	char text[24];
	snprintf(text, sizeof(text), "%lu", (unsigned long)scores.points);
	setTextIfChanged(view.value[0], text);
	snprintf(text, sizeof(text), "%u of %u", (unsigned)scores.wins, (unsigned)scores.games);
	setTextIfChanged(view.value[1], text);
	snprintf(text, sizeof(text), "%u", (unsigned)scores.floorBest);
	setTextIfChanged(view.value[2], text);
	const int accuracy = shell::floorAccuracy(scores);
	if (accuracy < 0) {
		snprintf(text, sizeof(text), "--");
	} else {
		snprintf(text, sizeof(text), "%d%%", accuracy);
	}
	setTextIfChanged(view.value[3], text);
}

void close()
{
	if (view.screen == nullptr) return;
	lv_obj_t *back = view.returnTo;
	view = Screen{};
	if (back != nullptr) lv_screen_load_anim(back, LV_SCR_LOAD_ANIM_NONE, 0, 0, true);
}

void onBack(lv_event_t *)
{
	close();
}

void onName(lv_event_t *)
{
	setAvatar((uint8_t)((current + 1) % party::AVATAR_COUNT));
	pulse_audio::play(pulse_audio::Chirp::Tick);
	refresh();
}

void onFace(lv_event_t *)
{
	pulse_settings::openFacePicker(false);
}

void onLoad(lv_event_t *)
{
	refresh();
}

void statCell(lv_obj_t *card, int index, const char *label)
{
	const int32_t x = (index % 2) * CELL_W;
	const int32_t y = (index / 2) * CELL_H;
	view.value[index] = makeLabel(card, type::title(), colour::ink, x, y + space::md, CELL_W,
	                              LV_TEXT_ALIGN_CENTER);
	lv_label_set_text(view.value[index], "");
	lv_obj_t *l = makeLabel(card, type::caption(), colour::ink_dim, x, y + space::md + 34, CELL_W,
	                        LV_TEXT_ALIGN_CENTER);
	lv_label_set_text(l, label);
}

}  // namespace

void begin()
{
	load();
}

uint8_t avatar()
{
	load();
	return current;
}

const char *name()
{
	return party::avatarName(avatar());
}

void setAvatar(uint8_t a)
{
	load();
	current = (uint8_t)(a % party::AVATAR_COUNT);
	Preferences prefs;
	prefs.begin(NAME_STORE, false);
	char text[4];
	snprintf(text, sizeof(text), "%u", (unsigned)current);
	prefs.putString(NAME_KEY, text);
	prefs.end();
}

const shell::PlayerStats &stats()
{
	load();
	return scores;
}

void recordPartyGame(uint32_t points, bool won)
{
	load();
	shell::recordPartyGame(scores, points, won);
	saveStats();
}

bool recordFloorAnswer(bool right, uint16_t streak)
{
	load();
	const bool best = shell::recordFloorAnswer(scores, right, streak);
	saveStats();
	return best;
}

void open()
{
	if (view.screen != nullptr) return;
	load();
	view.returnTo = lv_screen_active();
	view.screen = lv_obj_create(nullptr);
	paintGround(view.screen);
	lv_obj_add_event_cb(view.screen, onLoad, LV_EVENT_SCREEN_LOAD_START, nullptr);

	const shell::PlaceInfo &place = shell::placeInfo(shell::Place::Me);
	buildHeader(view.screen, shell::words::BACK, place.name, onBack);
	attachBackSwipe(view.screen, onBack);

	view.name = makeTile(view.screen, INSET, CONTENT_Y, HALF_W, TILE_H, Icon::None, nullptr, "", "Tap to change",
	                     onName);
	view.face = makeTile(view.screen, INSET + HALF_W + TOUCH_GAP, CONTENT_Y, HALF_W, TILE_H, Icon::None, nullptr, "",
	                     "Your face", onFace);
	/* The face itself, small, at the top of its tile. */
	view.faceCanvas = pulse_face::makeCanvas(view.face.button);
	if (view.faceCanvas != nullptr) {
		lv_obj_set_size(view.faceCanvas, 48, 44);
		lv_image_set_inner_align(view.faceCanvas, LV_IMAGE_ALIGN_STRETCH);
		lv_obj_remove_flag(view.faceCanvas, LV_OBJ_FLAG_CLICKABLE);
		lv_obj_move_to_index(view.faceCanvas, 0);
	}

	lv_obj_t *card = makeSurface(view.screen, INSET, STATS_Y, SAFE_W, STATS_H);
	lv_obj_remove_flag(card, LV_OBJ_FLAG_CLICKABLE);
	statCell(card, 0, "Party points");
	statCell(card, 1, "Party wins");
	statCell(card, 2, "Best guess streak");
	statCell(card, 3, "Guesses right");

	refresh();
	lv_screen_load(view.screen);
}

}  // namespace pulse_me
