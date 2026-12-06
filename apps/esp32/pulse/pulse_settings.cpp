#include "pulse_settings.h"

#include <Arduino.h>
#include <Preferences.h>
#include <stdio.h>
#include <string.h>

#include <esp_heap_caps.h>
#include <stdlib.h>

#include "../../shell/places.h"
#include "pulse_audio.h"
#include "pulse_charm.h"
#include "pulse_design.h"
#include "pulse_offline.h"
#include "pulse_power.h"
#include "pulse_ui.h"
#include "pulse_wifi.h"

namespace pulse_settings {
namespace {

using namespace pulse_design;
using pulse_companion::Mood;
using pulse_face::Pose;
using pulse_face::Style;

constexpr const char *STORE = "anchor-ui";
constexpr const char *FACE_KEY = "face";

Action wifiAction = nullptr;
bool loaded = false;
bool chosen = false;
Style current = Style::Halo;

const char *storedName(Style style)
{
	switch (style) {
		case Style::Visor:
			return "visor";
		case Style::Pixel:
			return "pixel";
		case Style::Buddy:
			return "buddy";
		case Style::Halo:
		default:
			return "halo";
	}
}

void load()
{
	if (loaded) return;
	loaded = true;
	Preferences prefs;
	prefs.begin(STORE, true);
	const String saved = prefs.getString(FACE_KEY, "");
	prefs.end();
	chosen = saved.length() > 0;
	for (int i = 0; i < (int)Style::Count; i++) {
		if (saved == storedName((Style)i)) current = (Style)i;
	}
}

void save(Style style)
{
	Preferences prefs;
	prefs.begin(STORE, false);
	prefs.putString(FACE_KEY, storedName(style));
	prefs.end();
	current = style;
	chosen = true;
}

/* ---------------------------------------------------------------------------- sound and light -- */

/* Three steps each, cycled by a tap on the tile. The middle sound step and the middle light step are
 * what the unit always did: volume 60 and 70% brightness. */
struct Level {
	const char *name;
	uint8_t value;
};
constexpr Level SOUND[] = {{"On", 60}, {"Quiet", 30}, {"Off", 0}};
constexpr Level LIGHT[] = {{"Medium", 70}, {"High", 100}, {"Low", 40}};
constexpr int LEVELS = 3;
constexpr const char *SOUND_KEY = "sound";
constexpr const char *LIGHT_KEY = "bright";

int soundLevel = 0;
int lightLevel = 0;

int loadLevel(const char *key)
{
	Preferences prefs;
	prefs.begin(STORE, true);
	const int at = atoi(prefs.getString(key, "0").c_str());
	prefs.end();
	return at >= 0 && at < LEVELS ? at : 0;
}

void saveLevel(const char *key, int level)
{
	Preferences prefs;
	prefs.begin(STORE, false);
	char text[4];
	snprintf(text, sizeof(text), "%d", level);
	prefs.putString(key, text);
	prefs.end();
}

void applyLevels()
{
	pulse_audio::setVolume(SOUND[soundLevel].value);
	pulse_charm::setBrightness(LIGHT[lightLevel].value);
}

/* ------------------------------------------------------------------------------------ Settings -- */

struct SettingsScreen {
	lv_obj_t *screen = nullptr;
	lv_obj_t *returnTo = nullptr;
	TileView wifi;
	TileView sound;
	TileView light;
	TileView about;
} settings;

const char *wifiState()
{
	return pulse_wifi::connected() ? "Connected" : pulse_wifi::configured() ? "Not connected" : "Not set up";
}

void refreshSettings()
{
	if (settings.screen == nullptr) return;
	setTextIfChanged(settings.wifi.detail, wifiState());
	setTextIfChanged(settings.sound.detail, SOUND[soundLevel].name);
	setTextIfChanged(settings.light.detail, LIGHT[lightLevel].name);
}

void onSettingsScreen(lv_event_t *)
{
	refreshSettings();
}

void closeScreen(lv_obj_t *back)
{
	if (back != nullptr) lv_screen_load_anim(back, LV_SCR_LOAD_ANIM_NONE, 0, 0, true);
}

void onSettingsBack(lv_event_t *)
{
	if (settings.screen == nullptr) return;
	lv_obj_t *back = settings.returnTo;
	settings = SettingsScreen{};
	closeScreen(back);
}

void onWifiTile(lv_event_t *)
{
	if (wifiAction != nullptr) wifiAction();
}

void onSoundTile(lv_event_t *)
{
	soundLevel = (soundLevel + 1) % LEVELS;
	saveLevel(SOUND_KEY, soundLevel);
	applyLevels();
	pulse_audio::play(pulse_audio::Chirp::Tap);
	refreshSettings();
}

void onLightTile(lv_event_t *)
{
	lightLevel = (lightLevel + 1) % LEVELS;
	saveLevel(LIGHT_KEY, lightLevel);
	applyLevels();
	refreshSettings();
}

/* --------------------------------------------------------------------------------------- About -- */

/*
 * The one screen that names the board and the build. Everywhere else the unit is Anchor.
 */
constexpr int32_t ABOUT_ROW_H = 30;
constexpr int32_t ABOUT_LABEL_W = 110;

struct AboutScreen {
	lv_obj_t *screen = nullptr;
	lv_obj_t *returnTo = nullptr;
	lv_obj_t *value[6] = {nullptr, nullptr, nullptr, nullptr, nullptr, nullptr};
	lv_timer_t *beat = nullptr;
} about;

void refreshAbout()
{
	if (about.screen == nullptr) return;
	char text[48];
	const pulse_power::Battery &battery = pulse_power::state();
	if (!battery.pmu) {
		snprintf(text, sizeof(text), "No reading");
	} else if (!battery.battery) {
		snprintf(text, sizeof(text), "None fitted%s", battery.usb ? ", on USB" : "");
	} else if (battery.percent >= 0) {
		snprintf(text, sizeof(text), "%s%d%%%s", battery.percent_estimated ? "about " : "", (int)battery.percent,
		         battery.charging ? ", charging" : "");
	} else {
		snprintf(text, sizeof(text), "%u.%02u V", (unsigned)(battery.millivolts / 1000u),
		         (unsigned)((battery.millivolts % 1000u) / 10u));
	}
	setTextIfChanged(about.value[2], text);
	setTextIfChanged(about.value[3], wifiState());
	const unsigned long minutes = (unsigned long)(millis() / 60000u);
	snprintf(text, sizeof(text), "%lu min, %u KB free", minutes,
	         (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024u));
	setTextIfChanged(about.value[4], text);
}

void onAboutBeat(lv_timer_t *)
{
	refreshAbout();
}

void onAboutBack(lv_event_t *)
{
	if (about.screen == nullptr) return;
	if (about.beat != nullptr) lv_timer_delete(about.beat);
	lv_obj_t *back = about.returnTo;
	about = AboutScreen{};
	closeScreen(back);
}

void onPowerOff(lv_event_t *)
{
	pulse_ui::askPowerOff();
}

void aboutRow(int index, const char *label, const char *value)
{
	const int32_t y = CONTENT_Y + 44 + index * ABOUT_ROW_H;
	lv_obj_t *l = makeLabel(about.screen, type::label(), colour::ink_dim, INSET, y, ABOUT_LABEL_W,
	                        LV_TEXT_ALIGN_LEFT);
	lv_label_set_text(l, label);
	about.value[index] = makeLabel(about.screen, type::label(), colour::ink, INSET + ABOUT_LABEL_W, y,
	                               SAFE_W - ABOUT_LABEL_W, LV_TEXT_ALIGN_LEFT);
	/* One line each: LVGL only cuts a label short with dots when it has a height. */
	lv_label_set_long_mode(about.value[index], LV_LABEL_LONG_DOT);
	lv_obj_set_height(about.value[index], lv_font_get_line_height(type::label()));
	lv_label_set_text(about.value[index], value);
}

void openAbout()
{
	if (about.screen != nullptr) return;
	about.returnTo = lv_screen_active();
	about.screen = lv_obj_create(nullptr);
	paintGround(about.screen);
	buildHeader(about.screen, shell::words::BACK, "About", onAboutBack);
	attachBackSwipe(about.screen, onAboutBack);

	lv_obj_t *os = makeLabel(about.screen, type::title(), colour::ink, INSET, CONTENT_Y, SAFE_W,
	                         LV_TEXT_ALIGN_LEFT);
	lv_label_set_text(os, shell::words::OS_NAME);
	char lvgl[24];
	snprintf(lvgl, sizeof(lvgl), "pulse, LVGL %d.%d.%d", LVGL_VERSION_MAJOR, LVGL_VERSION_MINOR,
	         LVGL_VERSION_PATCH);
	aboutRow(0, "Build", lvgl);
	aboutRow(1, "Board", "ESP32-S3 AMOLED 1.8");
	aboutRow(2, "Battery", "");
	aboutRow(3, "Wi-Fi", "");
	aboutRow(4, "Up", "");
	char snapshot[32];
	snprintf(snapshot, sizeof(snapshot), "Snapshot %s", pulse_offline::snapshotDay());
	aboutRow(5, "Data", snapshot);

	lv_obj_t *label = nullptr;
	lv_obj_t *power = makeButton(about.screen, INSET, PRIMARY_Y, SAFE_W, PRIMARY_H, "Power off", type::heading(),
	                             &label);
	lv_obj_set_style_border_color(power, hex(colour::bad), LV_PART_MAIN);
	lv_obj_set_style_text_color(label, hex(colour::bad), LV_PART_MAIN);
	lv_obj_add_event_cb(power, onPowerOff, LV_EVENT_CLICKED, nullptr);

	refreshAbout();
	about.beat = lv_timer_create(onAboutBeat, 1000, nullptr);
	lv_screen_load(about.screen);
}

void onAboutTile(lv_event_t *)
{
	openAbout();
}

/* -------------------------------------------------------------------------------------- Picker -- */

/*
 * One face at a time, big, running through every mood on its own so the person choosing sees how
 * it looks on a bad day as well as a good one. The arrows step between faces; nothing is saved
 * until "Use this".
 */
constexpr Mood DEMO[] = {Mood::Content, Mood::Happy, Mood::Curious, Mood::Worried, Mood::Sleepy,
                         Mood::Lost};
constexpr uint32_t DEMO_MS = 1500;
/* The preview is the face at three quarters of its canvas, so a name and the primary action fit
 * under it. Tapping it shows the next face; a sideways swipe across it steps either way. */
constexpr int32_t PREVIEW_W = pulse_face::CANVAS_W * 3 / 4; /* 180 */
constexpr int32_t PREVIEW_H = pulse_face::CANVAS_H * 3 / 4; /* 168 */
constexpr int32_t PREVIEW_X = (PANEL_W - PREVIEW_W) / 2;
constexpr int32_t PREVIEW_Y = CONTENT_Y;
constexpr int32_t NAME_Y = PREVIEW_Y + PREVIEW_H + space::sm; /* 280 */

struct PickerScreen {
	lv_obj_t *screen = nullptr;
	lv_obj_t *returnTo = nullptr;
	HeaderView header;
	lv_obj_t *canvas = nullptr;
	lv_obj_t *name = nullptr;
	lv_timer_t *demo = nullptr;
	Style style = Style::Halo;
	Pose pose;
	size_t demoAt = 0;
	bool firstRun = false;
} picker;

void repaintPicker()
{
	pulse_face::paint(picker.canvas, picker.style, picker.pose, colour::raised);
}

void showPickedFace()
{
	char text[48];
	snprintf(text, sizeof(text), "%s, %d of %d", pulse_face::blurb(picker.style), (int)picker.style + 1,
	         (int)Style::Count);
	setHeader(picker.header, picker.firstRun ? "Pick a face" : "Face", text);
	lv_label_set_text(picker.name, pulse_face::name(picker.style));
	repaintPicker();
}

void onDemo(lv_timer_t *)
{
	picker.demoAt = (picker.demoAt + 1) % (sizeof(DEMO) / sizeof(DEMO[0]));
	picker.pose.mood = DEMO[picker.demoAt];
	repaintPicker();
}

void setPhase(void *, int32_t phase)
{
	picker.pose.phase = (uint8_t)phase;
	/* Only the moods that sweep or blink by phase need a frame for every step of it. */
	if (picker.pose.mood == Mood::Curious || picker.pose.mood == Mood::Lost || (phase & 15) == 0) {
		repaintPicker();
	}
}

void setLook(void *, int32_t look)
{
	picker.pose.look = (int8_t)look;
	if (picker.pose.mood == Mood::Curious) repaintPicker();
}

void step(int by)
{
	picker.style = pulse_face::next(picker.style, by);
	pulse_audio::play(pulse_audio::Chirp::Tick);
	showPickedFace();
}

void onPreview(lv_event_t *)
{
	step(1);
}

void onGesture(lv_event_t *)
{
	const lv_dir_t dir = lv_indev_get_gesture_dir(lv_indev_active());
	if (dir == LV_DIR_LEFT) step(1);
}

void closePicker()
{
	if (picker.screen == nullptr) return;
	lv_anim_delete(&picker, nullptr);
	if (picker.demo != nullptr) lv_timer_delete(picker.demo);
	lv_obj_t *back = picker.returnTo;
	picker = PickerScreen{};
	closeScreen(back);
}

void onUse(lv_event_t *)
{
	save(picker.style);
	closePicker();
}

void onPickerBack(lv_event_t *)
{
	closePicker();
}

}  // namespace

void begin(Action openWifi)
{
	wifiAction = openWifi;
	load();
	soundLevel = loadLevel(SOUND_KEY);
	lightLevel = loadLevel(LIGHT_KEY);
	applyLevels();
}

Style face()
{
	load();
	return current;
}

bool faceChosen()
{
	load();
	return chosen;
}

void openSettings()
{
	if (settings.screen != nullptr) return;
	settings.returnTo = lv_screen_active();
	settings.screen = lv_obj_create(nullptr);
	paintGround(settings.screen);
	lv_obj_add_event_cb(settings.screen, onSettingsScreen, LV_EVENT_SCREEN_LOAD_START, nullptr);

	const shell::PlaceInfo &place = shell::placeInfo(shell::Place::Settings);
	buildHeader(settings.screen, shell::words::BACK, place.name, onSettingsBack);
	attachBackSwipe(settings.screen, onSettingsBack);

	constexpr int32_t RIGHT = INSET + HALF_W + TOUCH_GAP;
	constexpr int32_t LOWER = CONTENT_Y + GRID_H + TOUCH_GAP;
	settings.wifi = makeTile(settings.screen, INSET, CONTENT_Y, HALF_W, GRID_H, Icon::None, LV_SYMBOL_WIFI,
	                         "Wi-Fi", "", onWifiTile);
	settings.sound = makeTile(settings.screen, RIGHT, CONTENT_Y, HALF_W, GRID_H, Icon::None, LV_SYMBOL_VOLUME_MAX,
	                          "Sound", "", onSoundTile);
	settings.light = makeTile(settings.screen, INSET, LOWER, HALF_W, GRID_H, Icon::None, LV_SYMBOL_EYE_OPEN,
	                          "Brightness", "", onLightTile);
	settings.about = makeTile(settings.screen, RIGHT, LOWER, HALF_W, GRID_H, Icon::Anchor, nullptr, "About",
	                          "Build, power off", onAboutTile);
	/* The three tiles that show a value always show one. */
	showIfChanged(settings.wifi.detail, true);
	showIfChanged(settings.sound.detail, true);
	showIfChanged(settings.light.detail, true);

	refreshSettings();
	lv_screen_load(settings.screen);
}

void openFacePicker(bool firstRun)
{
	if (picker.screen != nullptr) return;
	picker.returnTo = lv_screen_active();
	picker.style = face();
	picker.firstRun = firstRun;
	picker.screen = lv_obj_create(nullptr);
	paintGround(picker.screen);
	lv_obj_remove_flag(picker.screen, LV_OBJ_FLAG_SCROLLABLE);
	lv_obj_add_event_cb(picker.screen, onGesture, LV_EVENT_GESTURE, nullptr);

	picker.header = buildHeader(picker.screen, firstRun ? "Later" : shell::words::BACK, "", onPickerBack);
	attachBackSwipe(picker.screen, onPickerBack);

	/* A raised card the face sits on, so it reads as the thing to tap. */
	lv_obj_t *card = lv_button_create(picker.screen);
	lv_obj_set_pos(card, PREVIEW_X - space::md, PREVIEW_Y);
	lv_obj_set_size(card, PREVIEW_W + 2 * space::md, PREVIEW_H);
	lv_obj_set_style_bg_color(card, hex(colour::raised), LV_PART_MAIN);
	lv_obj_set_style_border_color(card, hex(colour::edge), LV_PART_MAIN);
	lv_obj_set_style_border_width(card, 1, LV_PART_MAIN);
	lv_obj_set_style_radius(card, radius::lg, LV_PART_MAIN);
	lv_obj_set_style_shadow_width(card, 0, LV_PART_MAIN);
	lv_obj_set_style_pad_all(card, 0, LV_PART_MAIN);
	lv_obj_set_style_border_color(card, hex(colour::accent), LV_PART_MAIN | LV_STATE_PRESSED);
	lv_obj_add_event_cb(card, onPreview, LV_EVENT_CLICKED, nullptr);
	picker.canvas = pulse_face::makeCanvas(card);
	if (picker.canvas != nullptr) {
		lv_obj_set_pos(picker.canvas, space::md, 0);
		lv_obj_set_size(picker.canvas, PREVIEW_W, PREVIEW_H);
		lv_image_set_inner_align(picker.canvas, LV_IMAGE_ALIGN_STRETCH);
		lv_obj_remove_flag(picker.canvas, LV_OBJ_FLAG_CLICKABLE);
	}

	picker.name = makeLabel(picker.screen, type::title(), colour::ink, INSET, NAME_Y, SAFE_W, LV_TEXT_ALIGN_CENTER);
	lv_obj_t *hint = makeLabel(picker.screen, type::caption(), colour::ink_dim, INSET, NAME_Y + 32, SAFE_W,
	                           LV_TEXT_ALIGN_CENTER);
	lv_label_set_text(hint, "Tap the face for the next one");

	makePrimary(picker.screen, "Use this face", onUse);

	picker.pose = Pose{};
	picker.demoAt = 0;
	picker.demo = lv_timer_create(onDemo, DEMO_MS, nullptr);

	lv_anim_t phase;
	lv_anim_init(&phase);
	lv_anim_set_var(&phase, &picker);
	lv_anim_set_exec_cb(&phase, setPhase);
	lv_anim_set_values(&phase, 0, 255);
	lv_anim_set_duration(&phase, 2400);
	lv_anim_set_repeat_count(&phase, LV_ANIM_REPEAT_INFINITE);
	lv_anim_start(&phase);

	lv_anim_t look;
	lv_anim_init(&look);
	lv_anim_set_var(&look, &picker);
	lv_anim_set_exec_cb(&look, setLook);
	lv_anim_set_values(&look, -10, 10);
	lv_anim_set_duration(&look, 1100);
	lv_anim_set_playback_duration(&look, 1100);
	lv_anim_set_repeat_count(&look, LV_ANIM_REPEAT_INFINITE);
	lv_anim_set_path_cb(&look, lv_anim_path_ease_in_out);
	lv_anim_start(&look);

	showPickedFace();
	lv_screen_load(picker.screen);
}

}  // namespace pulse_settings
