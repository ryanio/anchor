#include "pulse_places.h"

#include <lvgl.h>
#include <stdio.h>

#include "pulse_design.h"
#include "pulse_me.h"

namespace pulse_places {
namespace {

using namespace pulse_design;

Actions actions;
char trendingNote[40] = "";

struct PlaceScreen {
	lv_obj_t *screen = nullptr;
	lv_obj_t *returnTo = nullptr;
	TileView first;
	TileView second;
} view;

void close()
{
	if (view.screen == nullptr) return;
	lv_obj_t *back = view.returnTo;
	view = PlaceScreen{};
	if (back != nullptr) lv_screen_load_anim(back, LV_SCR_LOAD_ANIM_NONE, 0, 0, true);
}

void onBack(lv_event_t *)
{
	close();
}

/* Each tile carries its action as user data. */
void onTile(lv_event_t *event)
{
	Action action = (Action)lv_event_get_user_data(event);
	if (action != nullptr) action();
}

void onLoad(lv_event_t *)
{
	if (view.screen == nullptr || view.second.detail == nullptr) return;
	/* Coming back from Floor Guess with a new best, or from a party game, says so at once. */
	char text[48];
	if (lv_obj_get_user_data(view.screen) == (void *)(uintptr_t)shell::Place::Play) {
		snprintf(text, sizeof(text), "Higher or lower? Best streak %u", (unsigned)pulse_me::stats().floorBest);
		setTextIfChanged(view.second.detail, text);
	} else {
		setTextIfChanged(view.first.detail, trendingNote[0] != '\0' ? trendingNote : "What is trending");
	}
}

void build(shell::Place place)
{
	view.returnTo = lv_screen_active();
	view.screen = lv_obj_create(nullptr);
	paintGround(view.screen);
	lv_obj_set_user_data(view.screen, (void *)(uintptr_t)place);
	lv_obj_add_event_cb(view.screen, onLoad, LV_EVENT_SCREEN_LOAD_START, nullptr);
	const shell::PlaceInfo &info = shell::placeInfo(place);
	buildHeader(view.screen, shell::words::BACK, info.name, onBack);
	attachBackSwipe(view.screen, onBack);

	constexpr int32_t LOWER = CONTENT_Y + GRID_H + TOUCH_GAP;
	if (place == shell::Place::Play) {
		view.first = makeTile(view.screen, INSET, CONTENT_Y, SAFE_W, GRID_H, Icon::None, nullptr, "Party",
		                      "Host a room, join one, or practice", onTile, (void *)actions.party);
		view.second = makeTile(view.screen, INSET, LOWER, SAFE_W, GRID_H, Icon::None, nullptr, "Floor Guess", "",
		                       onTile, (void *)actions.floor);
	} else {
		view.first = makeTile(view.screen, INSET, CONTENT_Y, SAFE_W, GRID_H, Icon::Market, nullptr, "Trending", "",
		                      onTile, (void *)actions.trending);
		view.second = makeTile(view.screen, INSET, LOWER, SAFE_W, GRID_H, Icon::None, nullptr, "Spin",
		                       "A wheel of trending tokens", onTile, (void *)actions.spin);
	}
	showIfChanged(view.first.detail, true);
	showIfChanged(view.second.detail, true);
	lv_obj_send_event(view.screen, LV_EVENT_SCREEN_LOAD_START, nullptr);
	lv_screen_load(view.screen);
}

}  // namespace

void begin(const Actions &with)
{
	actions = with;
}

void open(shell::Place place)
{
	switch (place) {
		case shell::Place::Me:
			if (actions.me != nullptr) actions.me();
			return;
		case shell::Place::Settings:
			if (actions.settings != nullptr) actions.settings();
			return;
		case shell::Place::Play:
		case shell::Place::Market:
			if (view.screen == nullptr) build(place);
			return;
		default:
			return;
	}
}

void setTrendingNote(const char *note)
{
	snprintf(trendingNote, sizeof(trendingNote), "%s", note == nullptr ? "" : note);
}

}  // namespace pulse_places
