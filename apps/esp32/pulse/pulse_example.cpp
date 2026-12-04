#include "pulse_example.h"

#include <lvgl.h>
#include <stdio.h>

#include "pulse_design.h"

namespace pulse_example {
namespace {

using namespace pulse_design;

/* Lives for the whole run: the screen object, the screen to return to, and the data. */
lv_obj_t *screen = nullptr;
lv_obj_t *previous = nullptr;
unsigned shownCount = 0;

/* Lives only while the screen is showing. Every pointer here is null in between. */
lv_obj_t *value = nullptr;
bool populated = false;

/* Words go through `setTextIfChanged`: a label written with the same text still invalidates, and a
 * screen refreshed on a beat would then never let the panel idle. */
void show()
{
	if (!populated) return;
	char text[24];
	snprintf(text, sizeof(text), "%u", shownCount);
	setTextIfChanged(value, text);
}

void onBack(lv_event_t *)
{
	if (lv_screen_active() == screen && previous != nullptr) lv_screen_load(previous);
}

/* Build every child. Positions come from `pulse_design`: `INSET` keeps clear of the corners that are
 * not on the glass, and every button is `makeButton`, which grows its hit area for a fingertip. */
void populate()
{
	if (populated) return;
	populated = true;
	lv_obj_t *back = makeButton(screen, INSET, 24, 84, 44, "Back", type::label());
	lv_obj_add_event_cb(back, onBack, LV_EVENT_CLICKED, nullptr);
	lv_obj_t *title = makeLabel(screen, type::title(), colour::ink, INSET, 96, SAFE_W, LV_TEXT_ALIGN_CENTER);
	lv_label_set_text(title, "Example");
	value = makeLabel(screen, type::hero(), colour::accent, INSET, 180, SAFE_W, LV_TEXT_ALIGN_CENTER);
	lv_obj_t *note = makeLabel(screen, type::body(), colour::ink_dim, INSET, 250, SAFE_W, LV_TEXT_ALIGN_CENTER);
	lv_label_set_long_mode(note, LV_LABEL_LONG_WRAP);
	lv_label_set_text(note, "Built on every visit, deleted on the way out.");
	show();
}

/* Delete every child and forget the pointers. Timers and animations you started go here too. */
void depopulate()
{
	if (!populated) return;
	lv_obj_clean(screen);
	value = nullptr;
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
	previous = lv_screen_active();
	lv_screen_load(screen);
}

bool active()
{
	return screen != nullptr && lv_screen_active() == screen;
}

void setCount(unsigned count)
{
	shownCount = count;
	show();
}

}  // namespace pulse_example
