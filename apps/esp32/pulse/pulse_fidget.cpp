#include "pulse_fidget.h"

#include <Arduino.h>
#include <esp_heap_caps.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "pulse_audio.h"
#include "pulse_charm.h"
#include "pulse_charm_model.h"
#include "pulse_design.h"
#include "pulse_offline.h"

namespace pulse_fidget {
namespace {

using namespace pulse_design;
using pulse_charm::Spinner;

/* ------------------------------------------------------------------------------------ geometry -- */

/* The canvas holds the pointer above the wheel as well as the wheel: 256 x 272 x 2 bytes = 139 KB of
 * PSRAM, freed with the canvas. */
constexpr int32_t CANVAS_W = 256;
constexpr int32_t CANVAS_H = 272;
constexpr int32_t CANVAS_X = (PANEL_W - CANVAS_W) / 2; /* 56: even, as every column start should be */
constexpr int32_t CANVAS_Y = 72;
constexpr int32_t CX = CANVAS_W / 2;
constexpr int32_t CY = 146;
constexpr int32_t RADIUS = 118;
constexpr int32_t RING = 74; /* the slices' width; inside it is the hub */
constexpr int32_t HUB = 30;
/* A finger nearer the centre than this gives no usable angle, so it does not turn the wheel. */
constexpr int32_t DEAD_CENTRE = 26;

constexpr int32_t HEAD_Y = CANVAS_Y + CANVAS_H + space::sm; /* 352 */
constexpr int32_t SUB_Y = HEAD_Y + 34;                     /* 386 */

constexpr uint32_t FRAME_MS = 16;
constexpr uint32_t TICK_GAP_MS = 45; /* the click is rate-limited, or a fast spin is a buzz */

/* ------------------------------------------------------------------------------------- content -- */

struct Item {
	char symbol[12] = "";
	char price[16] = "";
	char change[10] = "";
	bool positive = false;
};

constexpr size_t MAX_ITEMS = 8;
constexpr size_t MIN_ITEMS = 3; /* fewer slices than this is not a wheel */

Item items[MAX_ITEMS];
size_t itemCount = 0;
/* What the feed last offered. The wheel takes it when it is next opened, never mid-spin. */
Item incoming[MAX_ITEMS];
size_t incomingCount = 0;
/* Whether those are the dated snapshot (`pulse_offline.h`) rather than a live list. */
bool itemsSnapshot = false;
bool incomingSnapshot = false;

/* With no rows at all, not even the snapshot's. Labelled "Offline pick" on screen, so nobody reads
 * them as data. */
const char *const FALLBACK[] = {"gm", "WAGMI", "HODL", "Touch grass", "Wen moon", "Ser", "LFG", "Few"};
constexpr size_t FALLBACK_COUNT = sizeof(FALLBACK) / sizeof(FALLBACK[0]);

bool offline()
{
	return itemCount < MIN_ITEMS;
}

int sliceCount()
{
	return offline() ? (int)FALLBACK_COUNT : (int)itemCount;
}

/* --------------------------------------------------------------------------------------- state -- */

lv_obj_t *screen = nullptr;
lv_obj_t *stage = nullptr;
lv_obj_t *wheel = nullptr;
lv_obj_t *head = nullptr;
lv_obj_t *sub = nullptr;
lv_timer_t *ticker = nullptr;
lv_obj_t *previous = nullptr;
bool populated = false;

Spinner spinner(8);
int paintedAt = -1000; /* the integer angle last painted */
int shownSlice = -1;
uint32_t lastStep = 0;
uint32_t lastTick = 0;
bool seeded = false;

/* The finger, while it is turning the wheel. */
bool turning = false;
float fingerAngle = 0.0f;
uint32_t fingerAt = 0;
bool dragged = false;

/* ----------------------------------------------------------------------------------- painting -- */

lv_color_t sliceColour(int slice)
{
	uint32_t base;
	if (offline()) {
		base = slice % 2 == 0 ? colour::accent : colour::warn;
	} else {
		const Item &item = items[slice];
		base = item.change[0] == '\0' || strcmp(item.change, "--") == 0 ? colour::ink_faint
		       : item.positive                                         ? colour::good
		                                                               : colour::bad;
	}
	/* Neighbours of the same colour are told apart by brightness. */
	return slice % 2 == 0 ? lv_color_hex(base) : lv_color_mix(lv_color_hex(base), lv_color_hex(colour::ground), 170);
}

void paint()
{
	if (wheel == nullptr) return;
	const int angle = (int)lroundf(spinner.angle()) % 360;
	paintedAt = angle;
	lv_canvas_fill_bg(wheel, hex(colour::ground), LV_OPA_COVER);
	lv_layer_t layer;
	lv_canvas_init_layer(wheel, &layer);

	const int slices = sliceCount();
	const float slice = 360.0f / (float)slices;
	for (int i = 0; i < slices; i++) {
		lv_draw_arc_dsc_t arc;
		lv_draw_arc_dsc_init(&arc);
		arc.center.x = CX;
		arc.center.y = CY;
		arc.radius = (uint16_t)RADIUS;
		arc.width = RING;
		arc.start_angle = (angle + (int)lroundf((float)i * slice)) % 360;
		arc.end_angle = (angle + (int)lroundf((float)(i + 1) * slice)) % 360;
		arc.color = sliceColour(i);
		lv_draw_arc(&layer, &arc);
	}
	/* The lines between slices, in the ground colour, so the slices read as separate. */
	for (int i = 0; i < slices; i++) {
		const float radians = ((float)angle + (float)i * slice) * (float)M_PI / 180.0f;
		lv_draw_line_dsc_t line;
		lv_draw_line_dsc_init(&line);
		line.p1.x = CX + (int32_t)lroundf(cosf(radians) * (float)(RADIUS - RING - 1));
		line.p1.y = CY + (int32_t)lroundf(sinf(radians) * (float)(RADIUS - RING - 1));
		line.p2.x = CX + (int32_t)lroundf(cosf(radians) * (float)(RADIUS + 1));
		line.p2.y = CY + (int32_t)lroundf(sinf(radians) * (float)(RADIUS + 1));
		line.width = 3;
		line.color = hex(colour::ground);
		lv_draw_line(&layer, &line);
	}
	/* The hub, with one notch that turns with it so a slow wheel is visibly turning. */
	lv_draw_rect_dsc_t hub;
	lv_draw_rect_dsc_init(&hub);
	hub.bg_color = hex(colour::raised);
	hub.border_color = hex(colour::edge);
	hub.border_width = 2;
	hub.radius = LV_RADIUS_CIRCLE;
	lv_area_t hubArea = {CX - HUB, CY - HUB, CX + HUB - 1, CY + HUB - 1};
	lv_draw_rect(&layer, &hub, &hubArea);
	{
		const float radians = (float)angle * (float)M_PI / 180.0f;
		lv_draw_line_dsc_t notch;
		lv_draw_line_dsc_init(&notch);
		notch.p1.x = CX + (int32_t)lroundf(cosf(radians) * 8.0f);
		notch.p1.y = CY + (int32_t)lroundf(sinf(radians) * 8.0f);
		notch.p2.x = CX + (int32_t)lroundf(cosf(radians) * (float)(HUB - 8));
		notch.p2.y = CY + (int32_t)lroundf(sinf(radians) * (float)(HUB - 8));
		notch.width = 5;
		notch.round_start = 1;
		notch.round_end = 1;
		notch.color = hex(colour::ink_dim);
		lv_draw_line(&layer, &notch);
	}
	/* The pointer, fixed at the top, pointing down into the slice that counts. */
	lv_draw_triangle_dsc_t pointer;
	lv_draw_triangle_dsc_init(&pointer);
	pointer.bg_color = hex(colour::ink);
	pointer.bg_opa = LV_OPA_COVER;
	pointer.p[0].x = CX - 13;
	pointer.p[0].y = CY - RADIUS - 24;
	pointer.p[1].x = CX + 13;
	pointer.p[1].y = CY - RADIUS - 24;
	pointer.p[2].x = CX;
	pointer.p[2].y = CY - RADIUS + 6;
	lv_draw_triangle(&layer, &pointer);
	lv_canvas_finish_layer(wheel, &layer);
}

/* ------------------------------------------------------------------------------------- words -- */

void describe(int slice, bool landed)
{
	char text[48];
	if (offline()) {
		setTextIfChanged(head, FALLBACK[slice % (int)FALLBACK_COUNT]);
		setTextIfChanged(sub, landed ? "Offline pick. No trending list yet." : "");
		setTextColourIfChanged(sub, colour::ink_dim);
		return;
	}
	const Item &item = items[slice];
	setTextIfChanged(head, item.symbol);
	/* A snapshot price is a day's reading, and says which day before the number. */
	char day[16] = "";
	if (itemsSnapshot) snprintf(day, sizeof(day), "%s: ", pulse_offline::snapshotDay());
	if (landed) {
		snprintf(text, sizeof(text), "%s%s  %s", day, item.price, item.change);
		setTextColourIfChanged(sub, item.positive ? colour::good : colour::bad);
	} else {
		snprintf(text, sizeof(text), "%s%s", day, item.price);
		setTextColourIfChanged(sub, colour::ink_dim);
	}
	setTextIfChanged(sub, text);
}

/* ------------------------------------------------------------------------------------- motion -- */

void stopTicker()
{
	if (ticker != nullptr) lv_timer_pause(ticker);
}

void land()
{
	const int slice = spinner.segmentAt();
	describe(slice, true);
	pulse_audio::play(pulse_audio::Chirp::Win);
	pulse_charm::noteActivity();
	Serial.printf("anchor-pulse-lvgl: wheel landed on %s\n",
	              offline() ? FALLBACK[slice % (int)FALLBACK_COUNT] : items[slice].symbol);
}

void frame(lv_timer_t *)
{
	const uint32_t now = lv_tick_get();
	const uint32_t dt = now - lastStep;
	lastStep = now;
	const bool moving = spinner.step(dt > 100 ? 100 : dt);
	if ((int)lroundf(spinner.angle()) % 360 != paintedAt) paint();
	const int slice = spinner.segmentAt();
	if (slice != shownSlice) {
		shownSlice = slice;
		if (moving) describe(slice, false);
		if (now - lastTick >= TICK_GAP_MS) {
			lastTick = now;
			pulse_audio::play(pulse_audio::Chirp::Tick);
		}
	}
	if (!moving && !spinner.dragging()) {
		stopTicker();
		land();
	}
}

void startTicker()
{
	lastStep = lv_tick_get();
	if (ticker == nullptr) {
		ticker = lv_timer_create(frame, FRAME_MS, nullptr);
	} else {
		lv_timer_resume(ticker);
	}
}

float angleOf(const lv_point_t &point, bool *usable)
{
	const float dx = (float)(point.x - (CANVAS_X + CX));
	const float dy = (float)(point.y - (CANVAS_Y + CY));
	*usable = dx * dx + dy * dy >= (float)(DEAD_CENTRE * DEAD_CENTRE);
	/* atan2 on screen coordinates (y down) is already clockwise from three o'clock, as LVGL's is. */
	return atan2f(dy, dx) * 180.0f / (float)M_PI;
}

void onWheel(lv_event_t *event)
{
	const lv_event_code_t code = lv_event_get_code(event);
	lv_indev_t *indev = lv_indev_active();
	if (indev == nullptr) return;
	lv_point_t point;
	lv_indev_get_point(indev, &point);
	const uint32_t now = lv_tick_get();
	if (!seeded) {
		/* A person's timing is the randomness; the simulator's clock is counted, so it repeats. */
		lv_rand_set_seed(now ^ 0x9E3779B9u);
		seeded = true;
	}

	if (code == LV_EVENT_PRESSED) {
		bool usable = false;
		fingerAngle = angleOf(point, &usable);
		fingerAt = now;
		turning = usable;
		dragged = false;
		if (turning) {
			spinner.grab();
			startTicker();
		}
		return;
	}
	if (code == LV_EVENT_PRESSING && turning) {
		bool usable = false;
		const float angle = angleOf(point, &usable);
		if (!usable) return;
		const float delta = Spinner::shortest(angle - fingerAngle);
		if (fabsf(delta) < 0.5f && !dragged) return;
		dragged = dragged || fabsf(delta) >= 2.0f;
		spinner.drag(delta, now - fingerAt);
		fingerAngle = angle;
		fingerAt = now;
		return;
	}
	if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
		/* A tap that did not turn the wheel spins it at a random speed, either way round. */
		if (!dragged) {
			const float speed = (float)lv_rand(700, 1500);
			spinner.fling(lv_rand(0, 1) ? speed : -speed);
		} else if (now - fingerAt > 80) {
			/* The finger stopped before it lifted: that is a placed wheel, not a flick. */
			spinner.drag(0.0f, now - fingerAt);
			spinner.release();
		} else {
			spinner.release();
		}
		turning = false;
		dragged = false;
		startTicker();
	}
}

void onBack(lv_event_t *)
{
	if (lv_screen_active() == screen && previous != nullptr) lv_screen_load(previous);
}

/* ---------------------------------------------------------------------------- the lifecycle ---- */

void depopulate()
{
	if (!populated) return;
	if (ticker != nullptr) {
		lv_timer_delete(ticker);
		ticker = nullptr;
	}
	lv_obj_clean(stage);
	wheel = head = sub = nullptr;
	populated = false;
	turning = false;
}

void populate()
{
	if (populated || screen == nullptr) return;
	populated = true;
	itemCount = incomingCount;
	itemsSnapshot = incomingSnapshot;
	for (size_t i = 0; i < itemCount; i++) items[i] = incoming[i];
	if (spinner.segments() != sliceCount()) spinner = Spinner(sliceCount());

	lv_obj_t *back = makeButton(stage, INSET, 24, 84, 44, "Back", type::label());
	lv_obj_add_event_cb(back, onBack, LV_EVENT_CLICKED, nullptr);
	lv_obj_t *title = makeLabel(stage, type::title(), colour::ink, INSET + 84 + space::md, 30,
	                            SAFE_W - 84 - space::md, LV_TEXT_ALIGN_RIGHT);
	lv_label_set_text(title, "Spin");

	void *pixels = heap_caps_malloc((size_t)CANVAS_W * CANVAS_H * 2u, MALLOC_CAP_SPIRAM);
	if (pixels != nullptr) {
		wheel = lv_canvas_create(stage);
		lv_canvas_set_buffer(wheel, pixels, CANVAS_W, CANVAS_H, LV_COLOR_FORMAT_RGB565);
		lv_obj_add_event_cb(
		    wheel, [](lv_event_t *e) { heap_caps_free(lv_event_get_user_data(e)); }, LV_EVENT_DELETE,
		    pixels);
		lv_obj_set_pos(wheel, CANVAS_X, CANVAS_Y);
		lv_obj_add_flag(wheel, LV_OBJ_FLAG_CLICKABLE);
		lv_obj_remove_flag(wheel, LV_OBJ_FLAG_SCROLL_CHAIN);
		lv_obj_add_event_cb(wheel, onWheel, LV_EVENT_PRESSED, nullptr);
		lv_obj_add_event_cb(wheel, onWheel, LV_EVENT_PRESSING, nullptr);
		lv_obj_add_event_cb(wheel, onWheel, LV_EVENT_RELEASED, nullptr);
		lv_obj_add_event_cb(wheel, onWheel, LV_EVENT_PRESS_LOST, nullptr);
	}

	head = makeLabel(stage, type::title(), colour::ink, INSET, HEAD_Y, SAFE_W, LV_TEXT_ALIGN_CENTER);
	sub = makeLabel(stage, type::body(), colour::ink_dim, INSET, SUB_Y, SAFE_W, LV_TEXT_ALIGN_CENTER);
	lv_label_set_long_mode(head, LV_LABEL_LONG_DOT);
	lv_label_set_long_mode(sub, LV_LABEL_LONG_DOT);
	lv_label_set_text(head, wheel != nullptr ? "Flick the wheel" : "No room for the wheel");
	char hint[48];
	if (wheel == nullptr) {
		hint[0] = '\0';
	} else if (itemsSnapshot && !offline()) {
		snprintf(hint, sizeof(hint), "Tokens from the %s snapshot", pulse_offline::snapshotDay());
	} else {
		snprintf(hint, sizeof(hint), "or tap it for a random spin");
	}
	lv_label_set_text(sub, hint);

	paintedAt = -1000;
	shownSlice = spinner.segmentAt();
	paint();
}

void onScreen(lv_event_t *event)
{
	if (lv_event_get_code(event) == LV_EVENT_SCREEN_LOAD_START) {
		populate();
	} else if (lv_event_get_code(event) == LV_EVENT_SCREEN_UNLOADED) {
		depopulate();
	}
}

}  // namespace

void begin()
{
	if (screen != nullptr) return;
	screen = lv_obj_create(nullptr);
	paintGround(screen);
	lv_obj_remove_flag(screen, LV_OBJ_FLAG_SCROLLABLE);
	lv_obj_add_event_cb(screen, onScreen, LV_EVENT_SCREEN_LOAD_START, nullptr);
	lv_obj_add_event_cb(screen, onScreen, LV_EVENT_SCREEN_UNLOADED, nullptr);
	stage = makePage(screen);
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

void setItems(const pulse_feed_view::Token *tokens, size_t count, bool snapshot)
{
	size_t next = 0;
	for (size_t i = 0; tokens != nullptr && i < count && next < MAX_ITEMS; i++) {
		if (tokens[i].symbol == nullptr || tokens[i].symbol[0] == '\0') continue;
		Item &item = incoming[next++];
		snprintf(item.symbol, sizeof(item.symbol), "%s", tokens[i].symbol);
		snprintf(item.price, sizeof(item.price), "%s", tokens[i].price == nullptr ? "" : tokens[i].price);
		snprintf(item.change, sizeof(item.change), "%s", tokens[i].change == nullptr ? "" : tokens[i].change);
		item.positive = tokens[i].changePositive;
	}
	/* Taken by `populate()`, so the wheel never re-cuts itself under a finger. */
	incomingCount = next;
	incomingSnapshot = snapshot;
}

}  // namespace pulse_fidget
