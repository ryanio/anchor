#include "pulse_design.h"

#include "pulse_keypad.h"

#include <stdio.h>
#include <string.h>

/* `lv_hit_test_info_t` is only declared in the public headers; its fields are in the private one.
 * The board's builder puts LVGL's `src/` on the include path and the simulator puts its root. */
#if __has_include("core/lv_obj_event_private.h")
#include "core/lv_obj_event_private.h"
#include "misc/lv_event_private.h"
#else
#include "src/core/lv_obj_event_private.h"
#include "src/misc/lv_event_private.h"
#endif

namespace pulse_design {

namespace {

/* ------------------------------------------------------------------------ the reading's metrics - */

/*
 * The card is inset a step from the panel and its content a step from the card, which puts the first
 * pixel of text at 32 — a step and a half outside the corner clearance, because the card's own
 * rounded corner is already inside it. The rows below the title are laid out by `SLOT`.
 */
constexpr int32_t CARD_INSET = space::md;
constexpr int32_t CARD_PAD = space::lg;
constexpr int32_t CARD_W = PANEL_W - 2 * CARD_INSET;
constexpr int32_t CARD_H = PANEL_H - 2 * CARD_INSET;
constexpr int32_t CARD_INNER_W = CARD_W - 2 * CARD_PAD; /* 304 */
constexpr int32_t READING_TITLE_Y = space::lg;
constexpr int32_t READING_RULE_Y = 378;
/*
 * 389 and not 394, which is where it sat while it was the only thing on this line.
 *
 * The battery chip is 36px tall and bottoms out on the safe rectangle, so its centre line is at 410
 * on the panel; a 16px footer at 394 centres at 415 and sat five pixels low against it. Invisible in
 * the arithmetic and immediately obvious in the render, which is the whole reason `sim/lvgl.sh`
 * exists.
 */
constexpr int32_t READING_FOOTER_Y = 389;

/*
 * The label column is the left third and the value column the right two thirds.
 *
 * That split is decided by the longest thing each column has to hold, not by taste — "Window" at
 * 22px is about 72px wide, comfortably inside a third, while the value is the number that grows.
 * Only slots 1-3 use it; the lead's label sits above its value and owns the full measure.
 */
constexpr int32_t READING_LABEL_W = CARD_INNER_W / 3;      /* 101 */
constexpr int32_t READING_VALUE_W = CARD_INNER_W - READING_LABEL_W; /* 203 */
constexpr int32_t READING_VALUE_X = CARD_PAD + READING_LABEL_W;

/*
 * The four slots, in rank order, as the two y-coordinates each one needs.
 *
 * These are not steps off the spacing scale and they are not arbitrary either: they are the panel
 * divided by the weights it has to carry. A 48px lead, a 32px second voice, two 22px supporting rows
 * and a footer is exactly the 424 of card available, and the gaps between them fall out of that
 * rather than being chosen. Everything here moved once already after looking at a render — the first
 * pass put the two supporting rows 40px apart, which read as two unrelated rows rather than a pair,
 * and pulled them to 44 with a wider gap above the first.
 *
 * `label_y` is fixed and `value_y` is where the value sits *at its slot's largest face*. A value that
 * has to step down a size is nudged down by `valueFont`'s `drop` so its baseline stays where the
 * label beside it expects — a 22px label against a 32px value aligned at the top looks like the
 * label floated, which is the thing `READING_LABEL_DROP` was fixing before there were slots.
 */
struct SlotMetrics {
	int32_t label_y;
	int32_t value_y;
	/* The lead: label above the value, both left-aligned across the full measure. */
	bool stacked;
};
constexpr SlotMetrics SLOT[4] = {
    {76, 100, true},
    {209, 202, false},
    {287, 284, false},
    {331, 328, false},
};

/* Where the two rules that separate the three weights sit. */
constexpr int32_t SLOT_DIVIDER_Y[2] = {182, 264};

/*
 * The footer is left-aligned rather than centred, and that is not a preference either.
 *
 * The battery chip now sits at the bottom right of the panel, on the same metadata line. A centred
 * age ran straight under it as soon as the string grew — "stale, 12m ago" is about 110px, which
 * starting from the centre of a 304px measure reaches x=239 against a chip that begins at 204. So
 * the line is now two things at two ends: how old on the left, how much charge on the right.
 */
constexpr int32_t READING_FOOTER_W = CARD_INNER_W - BATTERY_W - space::md; /* 160 */

/* ------------------------------------------------------------------------- the status's metrics - */

constexpr int32_t STATUS_BAR_W = 80;
constexpr int32_t STATUS_BAR_H = 4;
/* A narrower measure than the safe width, on purpose: a centred sentence set to the full 328 breaks
 * into lines of wildly different length and reads as ragged. A step in from each side gives two
 * balanced lines for the sentences these screens actually carry. */
constexpr int32_t STATUS_TEXT_W = SAFE_W - 2 * space::lg; /* 288 */

/* -------------------------------------------------------------------------- the input's metrics - */

/*
 * Back and the field share the header row, and the keypad takes everything under the context line:
 * the safe width, 300 tall from y=128 to the safe bottom at 428. Four rows of 69 px and three columns
 * of 104 px with 8 px between keys, about 8.3 x 5.5 mm on this glass. The ten-column `lv_keyboard`
 * this replaced had 27 to 32 px keys and was reported from the first physical session as extremely
 * hard to use; the 63 px rows before this layout were reported as small. A key cannot reach
 * `TOUCH_MIN` and still fit the alphabet on one screen, so this is as big as it gets. See
 * `pulse_keypad_model.h` for the layout and why it takes two taps a letter.
 *
 * The keypad keeps the same 20 px inset as every other screen: an earlier 8 px left its bottom
 * row's outer keys inside the rounded corners.
 */
constexpr int32_t INPUT_FIELD_X = HEADER_TITLE_X;
constexpr int32_t INPUT_FIELD_W = HEADER_TITLE_W; /* 220 */
constexpr int32_t INPUT_SUB_Y = CONTENT_Y - 6;    /* 98 */
constexpr int32_t INPUT_KB_X = INSET;
constexpr int32_t INPUT_KB_W = SAFE_W; /* 328 */
constexpr int32_t INPUT_KB_Y = 128;
constexpr int32_t INPUT_KB_H = CONTENT_BOTTOM - INPUT_KB_Y; /* 300 */

/*
 * Hidden, which LVGL's flex reads as "not in the track at all" — checked, not assumed.
 *
 * The status block's whole premise is that an unused slot costs no space, so this was measured
 * against the tree dump rather than eyeballed: the "Not set up" screen's visible run is 165 px and
 * it starts at content-relative y=121, which is exactly `(408 - 165) / 2` for the 408 px safe
 * height. Two hidden labels below it contribute nothing.
 *
 * Worth recording how that reading nearly went wrong, because the same trap is waiting for the next
 * person who checks a layout this way: **`lv_obj_get_x/y` in LVGL 9 are relative to the parent's
 * content box, not its outer edge.** Read as absolute panel coordinates they make a correctly
 * centred block look 20 px — one `INSET` — high, which is a bug that does not exist, and the fix for
 * it would have pushed the real layout 20 px low.
 */
void showIf(lv_obj_t *obj, bool visible)
{
	if (obj == nullptr) return;
	if (visible) {
		lv_obj_remove_flag(obj, LV_OBJ_FLAG_HIDDEN);
	} else {
		lv_obj_add_flag(obj, LV_OBJ_FLAG_HIDDEN);
	}
}

bool has(const char *text)
{
	return text != nullptr && text[0] != '\0';
}

/*
 * The largest face the headline fits in, rather than one size for every state.
 *
 * "Joining" and "Not set up" are the same kind of fact and want the same weight on the glass, but
 * they are seven characters and ten; setting both at a size chosen for the longer wastes the panel on
 * the shorter. There are no font metrics worth calling here — this is a character count against a
 * measured average, the same approximation `pulse_feed_view.cpp` already makes — so the thresholds
 * are deliberately conservative: Montserrat 48 runs about 26px a glyph and 328px is twelve of them,
 * and this stops at nine.
 */
/*
 * The same trick for a reading's value, and here it is not polish — it is the difference between a
 * price and a rumour of one.
 *
 * `$26,444,366` is a real row: it is in the simulator's seeds precisely because a real trending
 * response produced it, against a value column that is 203px wide. At 40px that is eleven glyphs of
 * about 22px, so it came out as `$26,444...` — and an ellipsised price is worse than a small one,
 * because a number with its tail cut off still reads as a number. Stepping down one face keeps every
 * digit. The ellipsis stays as the last resort below this, for a string no face will hold.
 *
 * ## Now it is per-slot, because the slots are different widths at different sizes
 *
 * The lead runs at 48px across the whole 304px measure, which is about eleven glyphs at Montserrat's
 * ~27px advance; slots 1-3 run at 32px and 22px in a 203px column, which is eleven and sixteen. The
 * thresholds below are those three counts, each one step conservative — the same character-count
 * approximation `headlineFont` and `pulse_feed_view.cpp` already make, for the same reason: there
 * are no font metrics worth calling here and an ellipsis is visible in the render when one is wrong.
 *
 * `drop` is what keeps a row's baseline where it was: the label beside it is positioned against the
 * slot's largest cap height, so a smaller value has to move down by the difference. About 0.73 of
 * the size is where a Montserrat baseline sits, which is close enough at these steps and was checked
 * in a render rather than trusted. The lead's label is *above* its value, so a shorter face there
 * changes nothing and the drop is zero.
 */
const lv_font_t *valueFont(int slot, const char *text, int32_t &drop)
{
	const size_t length = text == nullptr ? 0 : strlen(text);
	drop = 0;
	if (slot == 0) {
		if (length <= 10) return type::display();
		if (length <= 13) return type::hero();
		return type::shout();
	}
	if (slot == 1) {
		if (length <= 11) return type::shout();
		if (length <= 15) {
			drop = 6;
			return type::heading();
		}
		drop = 9;
		return type::body();
	}
	if (length <= 16) return type::subhead();
	drop = 3;
	return type::label();
}

const lv_font_t *headlineFont(const char *text)
{
	const size_t length = text == nullptr ? 0 : strlen(text);
	if (length <= 9) return type::display();
	if (length <= 13) return type::hero();
	return type::shout();
}

}  // namespace

/* ------------------------------------------------------------------------------- the primitives - */

lv_color_t hex(uint32_t rgb)
{
	return lv_color_hex(rgb);
}

bool setTextIfChanged(lv_obj_t *label, const char *text)
{
	if (label == nullptr) return false;
	if (text == nullptr) text = "";
	const char *now = lv_label_get_text(label);
	if (now != nullptr && strcmp(now, text) == 0) return false;
	lv_label_set_text(label, text);
	return true;
}

void showIfChanged(lv_obj_t *obj, bool show)
{
	if (obj == nullptr) return;
	const bool hidden = lv_obj_has_flag(obj, LV_OBJ_FLAG_HIDDEN);
	if (show && hidden) lv_obj_remove_flag(obj, LV_OBJ_FLAG_HIDDEN);
	if (!show && !hidden) lv_obj_add_flag(obj, LV_OBJ_FLAG_HIDDEN);
}

void setTextColourIfChanged(lv_obj_t *label, uint32_t rgb)
{
	if (label == nullptr) return;
	const lv_color_t want = lv_color_hex(rgb);
	if (lv_color_eq(lv_obj_get_style_text_color(label, LV_PART_MAIN), want)) return;
	lv_obj_set_style_text_color(label, want, LV_PART_MAIN);
}

uint32_t toneColour(Tone tone)
{
	switch (tone) {
		case Tone::Quiet:
			return colour::ink_dim;
		case Tone::Accent:
			return colour::accent;
		case Tone::Good:
			return colour::good;
		case Tone::Bad:
			return colour::bad;
		case Tone::Warn:
			return colour::warn;
		default:
			return colour::ink;
	}
}

lv_obj_t *makeLabel(lv_obj_t *parent, const lv_font_t *font, uint32_t rgb, int32_t x, int32_t y,
                    int32_t width, lv_text_align_t align)
{
	lv_obj_t *label = lv_label_create(parent);
	lv_obj_set_pos(label, x, y);
	lv_obj_set_width(label, width);
	lv_obj_set_style_text_font(label, font, LV_PART_MAIN);
	lv_obj_set_style_text_color(label, hex(rgb), LV_PART_MAIN);
	lv_obj_set_style_text_align(label, align, LV_PART_MAIN);
	/*
	 * Ellipsis rather than clip, everywhere, including the reading's values.
	 *
	 * A clipped string and a short string look identical, which on a panel showing money is a balance
	 * quietly missing a digit — the failure this project rates above every other. Three dots is the
	 * same fit problem reported rather than hidden, and `pulse_feed_view.cpp` already leans on that
	 * being visible: its nine-character budget for a status word was derived by watching one overflow.
	 */
	lv_label_set_long_mode(label, LV_LABEL_LONG_DOT);
	return label;
}

lv_obj_t *makeFlowLabel(lv_obj_t *parent, const lv_font_t *font, uint32_t rgb, int32_t width,
                        bool wrap)
{
	lv_obj_t *label = lv_label_create(parent);
	lv_obj_set_width(label, width);
	lv_obj_set_style_text_font(label, font, LV_PART_MAIN);
	lv_obj_set_style_text_color(label, hex(rgb), LV_PART_MAIN);
	lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
	lv_label_set_long_mode(label, wrap ? LV_LABEL_LONG_WRAP : LV_LABEL_LONG_DOT);
	return label;
}

/*
 * A button answers a little outside what it draws, mostly above and below.
 *
 * Ryan reported the buttons along the top and bottom of the panel as hard to hit. Those are the ones
 * within about 20 px of the glass edge (Explore at y=24, Cancel at y=14, the chooser's row ending at
 * y=428), where a fingertip is wider than the margin and a capacitive panel's reading of it is least
 * sure. The extra is 12 px vertically and only 4 px sideways, half the narrowest gap between two
 * buttons in a row (`CHOOSER_ACTION_GAP`), so neighbours never claim each other's presses.
 *
 * LVGL's own `ext_click_area` grows all four sides by one amount, so it sets the outer bound and the
 * hit-test event trims the sides back.
 */
constexpr int32_t BUTTON_HIT_GROW_X = 4;
constexpr int32_t BUTTON_HIT_GROW_Y = 12;

void onGrownHitTest(lv_event_t *event)
{
	lv_hit_test_info_t *info = (lv_hit_test_info_t *)lv_event_get_param(event);
	lv_obj_t *obj = (lv_obj_t *)lv_event_get_current_target(event);
	const intptr_t packed = (intptr_t)lv_event_get_user_data(event);
	const int32_t grow_x = (int32_t)(packed >> 8);
	const int32_t grow_y = (int32_t)(packed & 0xFF);
	lv_area_t area;
	lv_obj_get_coords(obj, &area);
	info->res = info->point->x >= area.x1 - grow_x && info->point->x <= area.x2 + grow_x &&
	            info->point->y >= area.y1 - grow_y && info->point->y <= area.y2 + grow_y;
}

void growHitArea(lv_obj_t *obj, int32_t grow_x, int32_t grow_y)
{
	if (obj == nullptr) return;
	lv_obj_set_ext_click_area(obj, grow_x > grow_y ? grow_x : grow_y);
	lv_obj_add_flag(obj, LV_OBJ_FLAG_ADV_HITTEST);
	lv_obj_add_event_cb(obj, onGrownHitTest, LV_EVENT_HIT_TEST,
	                    (void *)(intptr_t)((grow_x << 8) | (grow_y & 0xFF)));
}

lv_obj_t *makeButton(lv_obj_t *parent, int32_t x, int32_t y, int32_t w, int32_t h, const char *text,
                     const lv_font_t *font, lv_obj_t **label_out)
{
	lv_obj_t *button = lv_button_create(parent);
	lv_obj_set_pos(button, x, y);
	lv_obj_set_size(button, w, h);
	lv_obj_set_style_bg_color(button, hex(colour::raised), LV_PART_MAIN);
	lv_obj_set_style_bg_opa(button, LV_OPA_COVER, LV_PART_MAIN);
	lv_obj_set_style_border_color(button, hex(colour::edge), LV_PART_MAIN);
	lv_obj_set_style_border_width(button, 1, LV_PART_MAIN);
	lv_obj_set_style_radius(button, radius::sm, LV_PART_MAIN);
	lv_obj_set_style_shadow_width(button, 0, LV_PART_MAIN);
	lv_obj_set_style_pad_all(button, 0, LV_PART_MAIN);
	/* A press has to be loud on a controller that has never yet answered with a coordinate: it is the
	 * only thing on the glass that says the touch registered at all. */
	lv_obj_set_style_bg_color(button, hex(colour::accent), LV_PART_MAIN | LV_STATE_PRESSED);
	lv_obj_set_style_text_color(button, hex(colour::ground), LV_PART_MAIN | LV_STATE_PRESSED);
	lv_obj_t *label = lv_label_create(button);
	lv_label_set_text(label, text);
	lv_obj_set_style_text_font(label, font, LV_PART_MAIN);
	lv_obj_set_style_text_color(label, hex(colour::ink), LV_PART_MAIN);
	lv_obj_center(label);
	if (label_out != nullptr) *label_out = label;
	growHitArea(button, BUTTON_HIT_GROW_X, BUTTON_HIT_GROW_Y);
	return button;
}

lv_obj_t *makePage(lv_obj_t *parent)
{
	lv_obj_t *page = lv_obj_create(parent);
	lv_obj_set_pos(page, 0, 0);
	lv_obj_set_size(page, PANEL_W, PANEL_H);
	lv_obj_set_style_bg_opa(page, LV_OPA_TRANSP, LV_PART_MAIN);
	lv_obj_set_style_border_width(page, 0, LV_PART_MAIN);
	lv_obj_set_style_radius(page, 0, LV_PART_MAIN);
	lv_obj_set_style_pad_all(page, 0, LV_PART_MAIN);
	lv_obj_remove_flag(page, LV_OBJ_FLAG_SCROLLABLE);
	lv_obj_set_scrollbar_mode(page, LV_SCROLLBAR_MODE_OFF);
	/*
	 * Not clickable, and that is load-bearing rather than tidy.
	 *
	 * `lv_obj_create` makes a clickable object, so a transparent full-panel page over the ambient
	 * screen would swallow every touch — and the ambient screen's whole gesture is that the panel *is*
	 * the button while no network is saved. A page is a layer, not a target.
	 */
	lv_obj_remove_flag(page, LV_OBJ_FLAG_CLICKABLE);
	return page;
}

lv_obj_t *makeRule(lv_obj_t *parent, int32_t x, int32_t y, int32_t w, uint32_t rgb)
{
	lv_obj_t *rule = lv_obj_create(parent);
	lv_obj_set_pos(rule, x, y);
	lv_obj_set_size(rule, w, 1);
	lv_obj_set_style_bg_color(rule, hex(rgb), LV_PART_MAIN);
	lv_obj_set_style_bg_opa(rule, LV_OPA_COVER, LV_PART_MAIN);
	lv_obj_set_style_border_width(rule, 0, LV_PART_MAIN);
	lv_obj_set_style_radius(rule, 0, LV_PART_MAIN);
	lv_obj_set_style_pad_all(rule, 0, LV_PART_MAIN);
	lv_obj_remove_flag(rule, LV_OBJ_FLAG_SCROLLABLE);
	lv_obj_remove_flag(rule, LV_OBJ_FLAG_CLICKABLE);
	return rule;
}

lv_obj_t *makeSurface(lv_obj_t *parent, int32_t x, int32_t y, int32_t w, int32_t h)
{
	lv_obj_t *card = lv_obj_create(parent);
	lv_obj_set_pos(card, x, y);
	lv_obj_set_size(card, w, h);
	lv_obj_set_style_bg_color(card, hex(colour::surface), LV_PART_MAIN);
	lv_obj_set_style_bg_opa(card, LV_OPA_COVER, LV_PART_MAIN);
	lv_obj_set_style_border_color(card, hex(colour::edge), LV_PART_MAIN);
	lv_obj_set_style_border_width(card, 1, LV_PART_MAIN);
	lv_obj_set_style_radius(card, radius::lg, LV_PART_MAIN);
	lv_obj_set_style_pad_all(card, 0, LV_PART_MAIN);
	lv_obj_remove_flag(card, LV_OBJ_FLAG_SCROLLABLE);
	lv_obj_set_scrollbar_mode(card, LV_SCROLLBAR_MODE_OFF);
	return card;
}

void paintGround(lv_obj_t *screen)
{
	lv_obj_set_style_bg_color(screen, hex(colour::ground), LV_PART_MAIN);
	lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, LV_PART_MAIN);
	lv_obj_set_style_pad_all(screen, 0, LV_PART_MAIN);
	lv_obj_remove_flag(screen, LV_OBJ_FLAG_SCROLLABLE);
	lv_obj_set_scrollbar_mode(screen, LV_SCROLLBAR_MODE_OFF);
}

/* ------------------------------------------------------------------------------ the touch grid --- */

lv_obj_t *makeBackButton(lv_obj_t *parent, const char *text, lv_event_cb_t on_back, void *user_data)
{
	char words[24];
	snprintf(words, sizeof(words), LV_SYMBOL_LEFT " %s", text == nullptr ? "" : text);
	lv_obj_t *back = makeButton(parent, INSET, HEADER_Y, BACK_W, BACK_H, words, type::body());
	lv_obj_add_flag(back, BACK_FLAG);
	if (on_back != nullptr) lv_obj_add_event_cb(back, on_back, LV_EVENT_CLICKED, user_data);
	return back;
}

namespace {

/* The gap a header's title has when an action sits at the right of the header. */
constexpr int32_t HEADER_TITLE_W_WITH_ACTION = HEADER_TITLE_W - TOUCH_MIN - TOUCH_GAP; /* 112 */

void placeHeaderTitle(const HeaderView &view, bool with_subtitle)
{
	const int32_t title_h = lv_font_get_line_height(type::title());
	if (!with_subtitle) {
		lv_obj_set_y(view.title, HEADER_Y + (HEADER_H - title_h) / 2);
		return;
	}
	const int32_t sub_h = lv_font_get_line_height(type::caption());
	const int32_t top = HEADER_Y + (HEADER_H - title_h - sub_h - space::xs) / 2;
	lv_obj_set_y(view.title, top);
	lv_obj_set_y(view.subtitle, top + title_h + space::xs);
}

}  // namespace

HeaderView buildHeader(lv_obj_t *parent, const char *back_text, const char *title, lv_event_cb_t on_back,
                       void *user_data, const char *action)
{
	HeaderView view;
	view.back = makeBackButton(parent, back_text, on_back, user_data);
	const int32_t width = action != nullptr ? HEADER_TITLE_W_WITH_ACTION : HEADER_TITLE_W;
	view.title = makeLabel(parent, type::title(), colour::ink, HEADER_TITLE_X, HEADER_Y, width,
	                       LV_TEXT_ALIGN_LEFT);
	lv_label_set_long_mode(view.title, LV_LABEL_LONG_DOT);
	lv_obj_set_height(view.title, lv_font_get_line_height(type::title()));
	view.subtitle = makeLabel(parent, type::caption(), colour::ink_dim, HEADER_TITLE_X, HEADER_Y, width,
	                          LV_TEXT_ALIGN_LEFT);
	lv_label_set_long_mode(view.subtitle, LV_LABEL_LONG_DOT);
	lv_obj_set_height(view.subtitle, lv_font_get_line_height(type::caption()));
	if (action != nullptr) {
		view.action = makeButton(parent, PANEL_W - INSET - TOUCH_MIN, HEADER_Y, TOUCH_MIN, BACK_H, action,
		                         type::body(), &view.action_label);
		lv_obj_add_flag(view.action, HEADER_FLAG);
	}
	setHeader(view, title, "");
	return view;
}

void setHeader(const HeaderView &view, const char *title, const char *subtitle)
{
	if (view.title == nullptr) return;
	setTextIfChanged(view.title, title == nullptr ? "" : title);
	const bool with_subtitle = subtitle != nullptr && subtitle[0] != '\0';
	setTextIfChanged(view.subtitle, with_subtitle ? subtitle : "");
	showIfChanged(view.subtitle, with_subtitle);
	placeHeaderTitle(view, with_subtitle);
}

void makeLoud(lv_obj_t *button, lv_obj_t *label)
{
	if (button == nullptr) return;
	lv_obj_set_style_bg_color(button, hex(colour::accent), LV_PART_MAIN);
	lv_obj_set_style_border_width(button, 0, LV_PART_MAIN);
	lv_obj_set_style_bg_color(button, hex(colour::ink), LV_PART_MAIN | LV_STATE_PRESSED);
	if (label != nullptr) lv_obj_set_style_text_color(label, hex(colour::ground), LV_PART_MAIN);
}

lv_obj_t *makePrimary(lv_obj_t *parent, const char *text, lv_event_cb_t on_tap, lv_obj_t **label_out,
                      void *user_data)
{
	lv_obj_t *label = nullptr;
	lv_obj_t *button = makeButton(parent, INSET, PRIMARY_Y, SAFE_W, PRIMARY_H, text, type::heading(), &label);
	makeLoud(button, label);
	if (on_tap != nullptr) lv_obj_add_event_cb(button, on_tap, LV_EVENT_CLICKED, user_data);
	if (label_out != nullptr) *label_out = label;
	return button;
}

/* ---------------------------------------------------------------------------------- the icons --- */

namespace {

/* Lucide draws on a 24-unit grid with a 2-unit stroke; these scale it to the object's size. */
struct Pen {
	lv_layer_t *layer;
	int32_t x0;
	int32_t y0;
	int32_t size;
	int32_t stroke;
	lv_color_t colour;

	int32_t px(float units) const { return (int32_t)(units * (float)size / 24.0f + 0.5f); }

	void line(float x1, float y1, float x2, float y2) const
	{
		lv_draw_line_dsc_t dsc;
		lv_draw_line_dsc_init(&dsc);
		dsc.p1.x = x0 + px(x1);
		dsc.p1.y = y0 + px(y1);
		dsc.p2.x = x0 + px(x2);
		dsc.p2.y = y0 + px(y2);
		dsc.width = stroke;
		dsc.color = colour;
		dsc.round_start = 1;
		dsc.round_end = 1;
		lv_draw_line(layer, &dsc);
	}

	void arc(float cx, float cy, float r, int32_t from, int32_t to) const
	{
		lv_draw_arc_dsc_t dsc;
		lv_draw_arc_dsc_init(&dsc);
		dsc.center.x = x0 + px(cx);
		dsc.center.y = y0 + px(cy);
		dsc.radius = (uint16_t)(px(r) + stroke / 2);
		dsc.width = stroke;
		dsc.start_angle = from;
		dsc.end_angle = to;
		dsc.color = colour;
		dsc.rounded = 1;
		lv_draw_arc(layer, &dsc);
	}

	void dot(float cx, float cy, float r) const
	{
		lv_draw_rect_dsc_t dsc;
		lv_draw_rect_dsc_init(&dsc);
		dsc.bg_color = colour;
		dsc.radius = LV_RADIUS_CIRCLE;
		const int32_t rr = px(r) > 1 ? px(r) : 2;
		lv_area_t area = {x0 + px(cx) - rr, y0 + px(cy) - rr, x0 + px(cx) + rr, y0 + px(cy) + rr};
		lv_draw_rect(layer, &dsc, &area);
	}

	void outline(float x, float y, float w, float h, float r) const
	{
		lv_draw_rect_dsc_t dsc;
		lv_draw_rect_dsc_init(&dsc);
		dsc.bg_opa = LV_OPA_TRANSP;
		dsc.border_color = colour;
		dsc.border_width = stroke;
		dsc.radius = px(r);
		lv_area_t area = {x0 + px(x), y0 + px(y), x0 + px(x + w) - 1, y0 + px(y + h) - 1};
		lv_draw_rect(layer, &dsc, &area);
	}
};

void drawIcon(lv_event_t *event)
{
	lv_obj_t *obj = (lv_obj_t *)lv_event_get_current_target(event);
	lv_layer_t *layer = lv_event_get_layer(event);
	const Icon icon = (Icon)(uintptr_t)lv_event_get_user_data(event);
	lv_area_t at;
	lv_obj_get_coords(obj, &at);
	const int32_t size = lv_area_get_width(&at);
	int32_t stroke = (size + 6) / 12;
	if (stroke < 2) stroke = 2;
	const Pen pen = {layer, at.x1, at.y1, size, stroke, lv_obj_get_style_text_color(obj, LV_PART_MAIN)};
	switch (icon) {
		case Icon::Anchor: /* lucide "anchor" */
			pen.arc(12, 5, 2.5f, 0, 360);
			pen.line(12, 8, 12, 22);
			pen.arc(12, 12, 10, 0, 180);
			pen.line(2, 12, 5, 12);
			pen.line(19, 12, 22, 12);
			break;
		case Icon::Play: /* lucide "gamepad-2", the body simplified to a rounded rectangle */
			pen.outline(2, 5.5f, 20, 13, 6);
			pen.line(6, 12, 10, 12);
			pen.line(8, 10, 8, 14);
			pen.dot(15, 13, 1.3f);
			pen.dot(18, 10.5f, 1.3f);
			break;
		case Icon::Market: /* lucide "trending-up" */
			pen.line(2, 17, 8.5f, 10.5f);
			pen.line(8.5f, 10.5f, 13.5f, 15.5f);
			pen.line(13.5f, 15.5f, 22, 7);
			pen.line(16, 7, 22, 7);
			pen.line(22, 7, 22, 13);
			break;
		case Icon::Me: /* lucide "smile" */
			pen.arc(12, 12, 10, 0, 360);
			pen.arc(12, 11, 5, 35, 145);
			pen.dot(9, 9, 1.3f);
			pen.dot(15, 9, 1.3f);
			break;
		case Icon::Settings: /* lucide "settings", the cog drawn as a ring with eight teeth */
			pen.arc(12, 12, 3, 0, 360);
			pen.arc(12, 12, 7, 0, 360);
			for (int i = 0; i < 8; i++) {
				static const float DX[8] = {1, 0.7071f, 0, -0.7071f, -1, -0.7071f, 0, 0.7071f};
				static const float DY[8] = {0, 0.7071f, 1, 0.7071f, 0, -0.7071f, -1, -0.7071f};
				pen.line(12 + DX[i] * 8.5f, 12 + DY[i] * 8.5f, 12 + DX[i] * 10.5f, 12 + DY[i] * 10.5f);
			}
			break;
		case Icon::None:
		default:
			break;
	}
}

}  // namespace

lv_obj_t *makeIcon(lv_obj_t *parent, Icon icon, int32_t size, uint32_t rgb)
{
	lv_obj_t *obj = lv_obj_create(parent);
	lv_obj_set_size(obj, size, size);
	lv_obj_set_style_bg_opa(obj, LV_OPA_TRANSP, LV_PART_MAIN);
	lv_obj_set_style_border_width(obj, 0, LV_PART_MAIN);
	lv_obj_set_style_pad_all(obj, 0, LV_PART_MAIN);
	lv_obj_set_style_radius(obj, 0, LV_PART_MAIN);
	lv_obj_set_style_text_color(obj, hex(rgb), LV_PART_MAIN);
	lv_obj_remove_flag(obj, LV_OBJ_FLAG_SCROLLABLE);
	lv_obj_remove_flag(obj, LV_OBJ_FLAG_CLICKABLE);
	lv_obj_add_flag(obj, LV_OBJ_FLAG_EVENT_BUBBLE);
	lv_obj_add_event_cb(obj, drawIcon, LV_EVENT_DRAW_MAIN, (void *)(uintptr_t)icon);
	return obj;
}

/* ----------------------------------------------------------------------------------- the tile --- */

TileView makeTile(lv_obj_t *parent, int32_t x, int32_t y, int32_t w, int32_t h, Icon icon,
                  const char *symbol, const char *name, const char *detail, lv_event_cb_t on_tap,
                  void *user_data)
{
	TileView view;
	view.button = lv_button_create(parent);
	lv_obj_t *b = view.button;
	lv_obj_set_pos(b, x, y);
	lv_obj_set_size(b, w, h);
	lv_obj_set_style_bg_color(b, hex(colour::raised), LV_PART_MAIN);
	lv_obj_set_style_bg_opa(b, LV_OPA_COVER, LV_PART_MAIN);
	lv_obj_set_style_border_color(b, hex(colour::edge), LV_PART_MAIN);
	lv_obj_set_style_border_width(b, 1, LV_PART_MAIN);
	lv_obj_set_style_radius(b, radius::lg, LV_PART_MAIN);
	lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
	lv_obj_set_style_pad_all(b, space::sm, LV_PART_MAIN);
	lv_obj_set_style_pad_row(b, space::xs, LV_PART_MAIN);
	/* Pressed is the accent on the border and a lighter fill, so the words stay readable. */
	lv_obj_set_style_bg_color(b, hex(colour::edge), LV_PART_MAIN | LV_STATE_PRESSED);
	lv_obj_set_style_border_color(b, hex(colour::accent), LV_PART_MAIN | LV_STATE_PRESSED);
	lv_obj_remove_flag(b, LV_OBJ_FLAG_SCROLLABLE);
	lv_obj_set_flex_flow(b, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_flex_align(b, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

	const int32_t inner = w - 2 * space::sm - 2; /* inside the 1 px border too */
	if (icon != Icon::None) {
		view.icon = makeIcon(b, icon, h >= 140 ? 48 : 36, colour::accent);
		lv_obj_set_style_margin_bottom(view.icon, space::xs, LV_PART_MAIN);
	} else if (symbol != nullptr && symbol[0] != '\0') {
		view.icon = makeFlowLabel(b, type::title(), colour::accent, inner, false);
		lv_label_set_text(view.icon, symbol);
	}
	view.name = makeFlowLabel(b, type::heading(), colour::ink, inner, false);
	lv_label_set_text(view.name, name == nullptr ? "" : name);
	view.detail = makeFlowLabel(b, type::label(), colour::ink_dim, inner, true);
	lv_label_set_text(view.detail, detail == nullptr ? "" : detail);
	showIf(view.detail, detail != nullptr && detail[0] != '\0');
	if (on_tap != nullptr) lv_obj_add_event_cb(b, on_tap, LV_EVENT_CLICKED, user_data);
	return view;
}

/* ------------------------------------------------------------------------------ the back swipe --- */

namespace {

lv_point_t swipeFrom = {0, 0};
bool swipeWatched = false;

void onSwipePressed(lv_event_t *event)
{
	lv_indev_t *indev = (lv_indev_t *)lv_event_get_current_target(event);
	if (indev != nullptr) lv_indev_get_point(indev, &swipeFrom);
}

struct SwipeBack {
	lv_event_cb_t cb;
	void *user_data;
};

void onGesture(lv_event_t *event)
{
	lv_indev_t *indev = lv_indev_active();
	if (indev == nullptr || swipeFrom.x > EDGE_SWIPE) return;
	if (lv_indev_get_gesture_dir(indev) != LV_DIR_RIGHT) return;
	SwipeBack *back = (SwipeBack *)lv_event_get_user_data(event);
	if (back == nullptr || back->cb == nullptr) return;
	/* No click on whatever the swipe started over when the finger lifts. */
	lv_indev_wait_release(indev);
	swipeFrom.x = PANEL_W;
	lv_event_t forwarded = *event;
	forwarded.user_data = back->user_data;
	back->cb(&forwarded);
}

void freeSwipe(lv_event_t *event)
{
	lv_free(lv_event_get_user_data(event));
}

}  // namespace

void attachBackSwipe(lv_obj_t *screen, lv_event_cb_t on_back, void *user_data)
{
	if (screen == nullptr || on_back == nullptr) return;
	if (!swipeWatched) {
		for (lv_indev_t *indev = lv_indev_get_next(nullptr); indev != nullptr; indev = lv_indev_get_next(indev)) {
			if (lv_indev_get_type(indev) != LV_INDEV_TYPE_POINTER) continue;
			lv_indev_add_event_cb(indev, onSwipePressed, LV_EVENT_PRESSED, nullptr);
			swipeWatched = true;
		}
	}
	SwipeBack *back = (SwipeBack *)lv_malloc(sizeof(SwipeBack));
	if (back == nullptr) return;
	back->cb = on_back;
	back->user_data = user_data;
	lv_obj_add_event_cb(screen, onGesture, LV_EVENT_GESTURE, back);
	lv_obj_add_event_cb(screen, freeSwipe, LV_EVENT_DELETE, back);
}

/* -------------------------------------------------------------------------------- the reading --- */

ReadingView buildReading(lv_obj_t *parent)
{
	ReadingView view;
	view.page = makePage(parent);
	view.card = makeSurface(view.page, CARD_INSET, CARD_INSET, CARD_W, CARD_H);

	view.title = makeLabel(view.card, type::title(), colour::ink, CARD_PAD, READING_TITLE_Y,
	                       CARD_INNER_W, LV_TEXT_ALIGN_LEFT);
	/* LVGL gives a fresh label the word "Text", which is harmless while this page is hidden behind a
	 * status and embarrassing for the one frame between `build()` and the first `update()`. */
	lv_label_set_text(view.title, "");

	/*
	 * Label and value are separate objects rather than one two-part string so that a value can carry
	 * a tone while its label does not — a P&L is green or pink, the word "P&L" never is.
	 */
	for (int slot = 0; slot < 4; slot++) {
		const SlotMetrics &metrics = SLOT[slot];
		if (metrics.stacked) {
			/*
			 * The lead's label is an eyebrow: small, dim, letter-spaced, sitting above the number it
			 * names. Same device as the status archetype's, and for the same reason — spacing is what
			 * stops a short word in a small face from reading as a second, quieter headline.
			 */
			view.slot_label[slot] = makeLabel(view.card, type::label(), colour::ink_dim, CARD_PAD,
			                                  metrics.label_y, CARD_INNER_W, LV_TEXT_ALIGN_LEFT);
			lv_obj_set_style_text_letter_space(view.slot_label[slot], 3, LV_PART_MAIN);
			view.slot_value[slot] = makeLabel(view.card, type::display(), colour::ink, CARD_PAD,
			                                  metrics.value_y, CARD_INNER_W, LV_TEXT_ALIGN_LEFT);
		} else {
			const lv_font_t *label_font = slot == 1 ? type::subhead() : type::label();
			const lv_font_t *value_font = slot == 1 ? type::shout() : type::subhead();
			const uint32_t label_colour = slot == 1 ? colour::ink_dim : colour::ink_faint;
			view.slot_label[slot] = makeLabel(view.card, label_font, label_colour, CARD_PAD,
			                                  metrics.label_y, READING_LABEL_W, LV_TEXT_ALIGN_LEFT);
			view.slot_value[slot] = makeLabel(view.card, value_font, colour::ink, READING_VALUE_X,
			                                  metrics.value_y, READING_VALUE_W, LV_TEXT_ALIGN_RIGHT);
		}
		lv_label_set_text(view.slot_label[slot], "");
		lv_label_set_text(view.slot_value[slot], "");
	}

	/*
	 * Two rules, one under the lead and one under the second voice.
	 *
	 * They are the cheapest way to say "these three weights are three different kinds of thing" to
	 * somebody who is reading the screen as shapes rather than words, which on an ambient display at
	 * three metres is most of the time. `colour::edge` and not `ink_faint`: a rule is a border, and
	 * the palette already has a role for that.
	 */
	for (int i = 0; i < 2; i++) {
		view.divider[i] = makeRule(view.card, CARD_PAD, SLOT_DIVIDER_Y[i], CARD_INNER_W);
	}

	makeRule(view.card, CARD_PAD, READING_RULE_Y, CARD_INNER_W);
	view.footer = makeLabel(view.card, type::caption(), colour::ink_faint, CARD_PAD,
	                        READING_FOOTER_Y, READING_FOOTER_W, LV_TEXT_ALIGN_LEFT);
	lv_label_set_text(view.footer, "");
	return view;
}

void setReadingSlot(const ReadingView &view, int slot, const char *label, const char *value,
                    Tone tone)
{
	if (view.card == nullptr || slot < 0 || slot >= 4) return;
	lv_label_set_text(view.slot_label[slot], label == nullptr ? "" : label);

	int32_t drop = 0;
	const lv_font_t *font = valueFont(slot, value, drop);
	const SlotMetrics &metrics = SLOT[slot];
	lv_obj_set_pos(view.slot_value[slot], metrics.stacked ? CARD_PAD : READING_VALUE_X,
	               metrics.value_y + drop);
	lv_obj_set_style_text_font(view.slot_value[slot], font, LV_PART_MAIN);
	lv_obj_set_style_text_color(view.slot_value[slot], hex(toneColour(tone)), LV_PART_MAIN);
	lv_label_set_text(view.slot_value[slot], value == nullptr ? "" : value);
}

/* --------------------------------------------------------------------------------- the status --- */

StatusView buildStatus(lv_obj_t *parent, bool with_actions)
{
	StatusView view;
	view.page = makePage(parent);
	lv_obj_set_style_pad_hor(view.page, INSET, LV_PART_MAIN);
	lv_obj_set_style_pad_ver(view.page, INSET, LV_PART_MAIN);
	/*
	 * A flex column, centred on its main axis — the one solver in this firmware, and the reason it is
	 * here rather than in the reading is that a status has a *variable* number of things to say. The
	 * reading always has four rows; a status has between two and six lines depending on which state it
	 * is, and a fixed y per slot is exactly what left 250px of dead panel under "not set up".
	 *
	 * LVGL's flex skips hidden children, so `applyStatus` hiding an empty slot does not leave a gap
	 * where it would have been — the whole block simply recentres.
	 */
	lv_obj_set_flex_flow(view.page, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_flex_align(view.page, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
	                      LV_FLEX_ALIGN_CENTER);
	/*
	 * Zero row gap, because the gaps are margins on the children and two sources of spacing is one
	 * too many. The default theme puts a `pad_row` on every `lv_obj`, which is not zero — the first
	 * render of this screen had ten pixels more between each pair than the scale asked for, and the
	 * whole block sat twenty pixels above centre because the extra gaps made the content taller than
	 * the centring arithmetic thought it was. Read off the tree dump, not guessed.
	 */
	lv_obj_set_style_pad_row(view.page, 0, LV_PART_MAIN);

	/* Letter-spaced, because an eyebrow is a category and not a word — the spacing is what stops
	 * "TRENDING" at 18px reading as a small headline above the real one. */
	view.eyebrow = makeFlowLabel(view.page, type::label(), colour::ink_dim, SAFE_W, false);
	lv_obj_set_style_text_letter_space(view.eyebrow, 3, LV_PART_MAIN);
	lv_label_set_text(view.eyebrow, "");

	view.headline = makeFlowLabel(view.page, type::hero(), colour::ink, SAFE_W, false);
	lv_obj_set_style_margin_top(view.headline, space::sm, LV_PART_MAIN);
	lv_label_set_text(view.headline, "");

	/* The tone, said a second time in a way that survives being looked at from across a room, where a
	 * 40px word is a shape and its colour is the only part still resolving. */
	view.bar = makeRule(view.page, 0, 0, STATUS_BAR_W, colour::ink);
	lv_obj_set_height(view.bar, STATUS_BAR_H);
	lv_obj_set_style_radius(view.bar, STATUS_BAR_H / 2, LV_PART_MAIN);
	lv_obj_set_style_margin_top(view.bar, space::lg, LV_PART_MAIN);

	view.detail = makeFlowLabel(view.page, type::subhead(), colour::ink, STATUS_TEXT_W, true);
	lv_obj_set_style_margin_top(view.detail, space::lg, LV_PART_MAIN);
	lv_label_set_text(view.detail, "");

	view.support = makeFlowLabel(view.page, type::body(), colour::ink_dim, STATUS_TEXT_W, true);
	lv_obj_set_style_margin_top(view.support, space::md, LV_PART_MAIN);
	lv_label_set_text(view.support, "");

	if (with_actions) {
		view.actions = lv_obj_create(view.page);
		lv_obj_set_size(view.actions, SAFE_W, STATUS_ACTION_H);
		lv_obj_set_style_bg_opa(view.actions, LV_OPA_TRANSP, LV_PART_MAIN);
		lv_obj_set_style_border_width(view.actions, 0, LV_PART_MAIN);
		lv_obj_set_style_pad_all(view.actions, 0, LV_PART_MAIN);
		lv_obj_set_style_margin_top(view.actions, space::lg, LV_PART_MAIN);
		lv_obj_remove_flag(view.actions, LV_OBJ_FLAG_SCROLLABLE);
		lv_obj_remove_flag(view.actions, LV_OBJ_FLAG_CLICKABLE);
		lv_obj_set_flex_flow(view.actions, LV_FLEX_FLOW_ROW);
		lv_obj_set_flex_align(view.actions, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
		                      LV_FLEX_ALIGN_CENTER);
		lv_obj_set_style_pad_column(view.actions, space::md, LV_PART_MAIN);
	}

	view.note = makeFlowLabel(view.page, type::caption(), colour::ink_faint, SAFE_W, false);
	lv_obj_set_style_margin_top(view.note, space::lg, LV_PART_MAIN);
	lv_label_set_text(view.note, "");

	return view;
}

void applyStatus(const StatusView &view, const StatusCopy &copy)
{
	if (view.page == nullptr) return;
	const uint32_t tone = toneColour(copy.tone);

	lv_label_set_text(view.eyebrow, has(copy.eyebrow) ? copy.eyebrow : "");
	showIf(view.eyebrow, has(copy.eyebrow));

	lv_obj_set_style_text_font(view.headline, headlineFont(copy.headline), LV_PART_MAIN);
	lv_obj_set_style_text_color(view.headline, hex(tone), LV_PART_MAIN);
	lv_label_set_text(view.headline, has(copy.headline) ? copy.headline : "");
	showIf(view.headline, has(copy.headline));

	lv_obj_set_style_bg_color(view.bar, hex(tone), LV_PART_MAIN);
	showIf(view.bar, has(copy.headline));

	lv_label_set_text(view.detail, has(copy.detail) ? copy.detail : "");
	showIf(view.detail, has(copy.detail));

	lv_label_set_text(view.support, has(copy.support) ? copy.support : "");
	showIf(view.support, has(copy.support));

	lv_label_set_text(view.note, has(copy.note) ? copy.note : "");
	showIf(view.note, has(copy.note));
}

/* -------------------------------------------------------------------------------- the chooser --- */

void onListScroll(lv_event_t *event);
void watchContacts();

ChooserView buildChooser(lv_obj_t *parent, const char *back_text, const char *title, lv_event_cb_t on_back,
                         const char *action)
{
	ChooserView view;
	view.page = makePage(parent);
	view.header = buildHeader(view.page, back_text, title, on_back, nullptr, action);
	view.title = view.header.title;

	/*
	 * The subtitle is `ink` rather than `ink_dim`.
	 *
	 * It was reported twice from the desk as looking "italicised" while rendering perfectly in the
	 * simulator. The cause was odd-column addressing on the CO5300, fixed in `pulse.ino`, but the
	 * brightness went up on the way and stayed: at `ink_dim` on near black this was the faintest text
	 * on the panel, and a line of context nobody can read may as well not be drawn.
	 */
	view.subtitle = makeLabel(view.page, type::body(), colour::ink, INSET, CONTENT_Y, SAFE_W,
	                          LV_TEXT_ALIGN_LEFT);
	lv_label_set_long_mode(view.subtitle, LV_LABEL_LONG_DOT);
	lv_label_set_text(view.subtitle, "");

	view.list = lv_list_create(view.page);
	lv_obj_add_event_cb(view.list, onListScroll, LV_EVENT_SCROLL, nullptr);
	watchContacts();
	lv_obj_set_pos(view.list, INSET, CHOOSER_LIST_TOP);
	lv_obj_set_size(view.list, SAFE_W, CHOOSER_LIST_SPAN);
	lv_obj_set_style_bg_opa(view.list, LV_OPA_TRANSP, LV_PART_MAIN);
	lv_obj_set_style_border_width(view.list, 0, LV_PART_MAIN);
	lv_obj_set_style_radius(view.list, 0, LV_PART_MAIN);
	lv_obj_set_style_pad_all(view.list, 0, LV_PART_MAIN);
	/* Rows a target's gap apart, so two neighbours never read as one. */
	lv_obj_set_style_pad_row(view.list, TOUCH_GAP, LV_PART_MAIN);
	/* The scrollbar is the only thing that tells somebody a seventh row exists. It is the fix for a
	 * list that silently held entries nobody could reach, so it is always on rather than fading. */
	lv_obj_set_scrollbar_mode(view.list, LV_SCROLLBAR_MODE_ON);
	/*
	 * Vertically only. The first render came back with a horizontal scrollbar across the bottom,
	 * because a row's content is a hair wider than the space left once the vertical bar has taken its
	 * six pixels, so the list was draggable sideways into nothing. A finger dragging down a list that
	 * also slides left is a list that fights back. Seen in the PNG, not deduced.
	 */
	lv_obj_set_scroll_dir(view.list, LV_DIR_VER);
	lv_obj_set_style_bg_color(view.list, hex(colour::ink_dim), LV_PART_SCROLLBAR);
	lv_obj_set_style_bg_opa(view.list, LV_OPA_COVER, LV_PART_SCROLLBAR);
	lv_obj_set_style_width(view.list, 4, LV_PART_SCROLLBAR);
	lv_obj_set_style_radius(view.list, 2, LV_PART_SCROLLBAR);
	return view;
}

void styleChooserRow(lv_obj_t *row)
{
	if (row == nullptr) return;
	lv_obj_set_style_bg_color(row, hex(colour::raised), LV_PART_MAIN);
	lv_obj_set_style_bg_opa(row, LV_OPA_COVER, LV_PART_MAIN);
	lv_obj_set_style_text_color(row, hex(colour::ink), LV_PART_MAIN);
	lv_obj_set_style_text_font(row, type::body(), LV_PART_MAIN);
	lv_obj_set_style_border_color(row, hex(colour::edge), LV_PART_MAIN);
	lv_obj_set_style_border_width(row, 1, LV_PART_MAIN);
	lv_obj_set_style_radius(row, radius::md, LV_PART_MAIN);
	lv_obj_set_style_pad_hor(row, space::md, LV_PART_MAIN);
	lv_obj_set_style_pad_ver(row, space::md, LV_PART_MAIN);
	/* A row is a target, so it is at least a finger tall however little it says. */
	lv_obj_set_style_min_height(row, TOUCH_MIN, LV_PART_MAIN);
	/* And what it says sits in the middle of that height, not at the top. LVGL places a content-sized
	 * row's lines at the top whatever the alignment says, so the row is a fixed target's height; a
	 * caller whose rows say more sets `LV_SIZE_CONTENT` back and lays them out as a centred column. */
	lv_obj_set_height(row, TOUCH_MIN);
	lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	/* A tap on a row half under the list's bottom edge is a tap, not a request to scroll it into
	 * view first. LVGL's scroll-on-focus started a scroll animation that the scroll guard below then
	 * read as a flick, so the tap was dropped. */
	lv_obj_remove_flag(row, LV_OBJ_FLAG_SCROLL_ON_FOCUS);
	/* Clear of the scrollbar, which the list draws inside its own right edge. Without this a row's
	 * trailing metadata ends underneath it and reads as clipped even though the label fits. */
	lv_obj_set_style_pad_right(row, space::md + 6, LV_PART_MAIN);
	delayPressHighlight(row);
}

/*
 * A row does not fire when the press was really part of a scroll.
 *
 * LVGL already refuses a click once a press has scrolled the list, but two cases get through, and
 * both were reported as "when im scrolling it accidentally taps on a network". A touch that lands
 * while the list is still coasting from a flick stops the coast and is then an ordinary tap on
 * whichever row slid under the finger. And a press that the scroll handler never claimed (it moved
 * less than LVGL's 10 px threshold before the lift) still ran while the list was moving under it.
 * So a row's click is refused when a list scrolled within `COASTING_MS` before the press, or at
 * any point after it.
 *
 * One callback on the input device and one per list, not two per row: a 32-network scan built 64
 * extra event descriptors in the LVGL pool, and the crowded-scan scenario ran out of room for a
 * layer buffer it had fitted before. The press highlight below rides on the same callbacks.
 */
constexpr uint32_t COASTING_MS = 120;

uint32_t lastListScrollMs = 0;
uint32_t contactStartedMs = 0;
bool contactStoppedCoast = false;

/*
 * A row in a scrolling list lights up only once a finger has rested on it, or on a real tap.
 *
 * LVGL marks the row under a finger pressed the moment it lands, and a swipe only becomes a scroll
 * after 10 px of travel, so a pressed style flashed the row a swipe started on before the list moved:
 * reported as "it highlights a row first and then it kinda glitchy".
 *
 * A delayed style transition does not fix it in LVGL 9.2. `update_obj_state` starts a transition
 * for every style that matches the new state, so a press ran the row's default-state transition
 * (no delay) alongside the delayed pressed one, and the row started fading to accent at once. The
 * default theme's own pressed darken and grow on list buttons also landed at touch-down.
 *
 * So a row has no pressed style at all. The highlight is `LIT`, a state this file sets: after
 * `PRESS_HIGHLIGHT_DELAY_MS` if the row is still pressed (a scroll clears LVGL's pressed state
 * first), or for `TAP_FLASH_MS` when a finger lifts sooner on a tap that scrolled nothing. A scroll
 * clears it. The sim's `wifi-drag` scenario holds this with `--expect-steady-drag`.
 */
constexpr lv_state_t LIT = LV_STATE_USER_1;
constexpr uint32_t PRESS_HIGHLIGHT_DELAY_MS = 120;
constexpr uint32_t TAP_FLASH_MS = 120;

lv_obj_t *waitingRow = nullptr; /* pressed, not yet lit */
lv_obj_t *litRow = nullptr;
lv_timer_t *highlightTimer = nullptr;

/* Rows are rebuilt from scan results while a finger may be down, so a remembered row is checked. */
bool alive(lv_obj_t *obj)
{
	return obj != nullptr && lv_obj_is_valid(obj);
}

void unlight()
{
	if (alive(litRow)) lv_obj_remove_state(litRow, LIT);
	litRow = nullptr;
}

void light(lv_obj_t *row)
{
	unlight();
	lv_obj_add_state(row, LIT);
	litRow = row;
}

void armHighlightTimer(uint32_t ms)
{
	if (highlightTimer == nullptr) return;
	lv_timer_set_period(highlightTimer, ms);
	lv_timer_reset(highlightTimer);
	lv_timer_resume(highlightTimer);
}

void onHighlightTimer(lv_timer_t *timer)
{
	lv_timer_pause(timer);
	lv_obj_t *row = waitingRow;
	waitingRow = nullptr;
	if (row == nullptr) {
		unlight(); /* a tap's flash has run its time */
	} else if (alive(row) && lv_obj_has_state(row, LV_STATE_PRESSED)) {
		light(row);
	}
}

void onListScroll(lv_event_t *)
{
	lastListScrollMs = lv_tick_get();
	waitingRow = nullptr;
	unlight();
}

void onContactStarted(lv_event_t *event)
{
	contactStartedMs = lv_tick_get();
	contactStoppedCoast = lastListScrollMs != 0 && contactStartedMs - lastListScrollMs < COASTING_MS;
	unlight();
	lv_obj_t *target = (lv_obj_t *)lv_event_get_param(event);
	waitingRow = target != nullptr && lv_obj_has_flag(target, LV_OBJ_FLAG_USER_1) ? target : nullptr;
	if (waitingRow != nullptr) {
		armHighlightTimer(PRESS_HIGHLIGHT_DELAY_MS);
	} else if (highlightTimer != nullptr) {
		lv_timer_pause(highlightTimer);
	}
}

/* `RELEASED` reaches the input device before the row's `CLICKED`, so a tap's flash is up before the
 * click handler runs, whether or not that handler then leaves the screen. */
void onContactEnded(lv_event_t *)
{
	lv_obj_t *row = waitingRow;
	waitingRow = nullptr;
	if (alive(row) && listTapAllowed()) {
		light(row);
		armHighlightTimer(TAP_FLASH_MS);
		return;
	}
	unlight();
	if (highlightTimer != nullptr) lv_timer_pause(highlightTimer);
}

void watchContacts()
{
	static bool watching = false;
	if (watching) return;
	lv_indev_t *indev = lv_indev_get_next(nullptr);
	if (indev == nullptr) return;
	lv_indev_add_event_cb(indev, onContactStarted, LV_EVENT_PRESSED, nullptr);
	lv_indev_add_event_cb(indev, onContactEnded, LV_EVENT_RELEASED, nullptr);
	highlightTimer = lv_timer_create(onHighlightTimer, PRESS_HIGHLIGHT_DELAY_MS, nullptr);
	lv_timer_pause(highlightTimer);
	watching = true;
}

bool listTapAllowed()
{
	const bool scrolledSincePress = lastListScrollMs != 0 && lastListScrollMs >= contactStartedMs;
	return !contactStoppedCoast && !scrolledSincePress;
}

void delayPressHighlight(lv_obj_t *row)
{
	/*
	 * The theme's pressed styles go: a 35/255 darken and a few pixels of grow on list buttons, and on
	 * plain buttons (the Explore rows) its pressed transition too. All of them land at touch-down.
	 */
	lv_obj_remove_style(row, nullptr, LV_PART_MAIN | LV_STATE_PRESSED);
	lv_obj_set_style_bg_color(row, hex(colour::accent), LV_PART_MAIN | LIT);
	lv_obj_set_style_text_color(row, hex(colour::ground), LV_PART_MAIN | LIT);
	/*
	 * One transition, on the default state, so it is the only one that matches either way. It
	 * replaces the theme's delayed one on buttons, which would hold the highlight 70 ms past a scroll.
	 */
	static const lv_style_prop_t props[] = {LV_STYLE_BG_COLOR, LV_STYLE_TEXT_COLOR, LV_STYLE_PROP_INV};
	static lv_style_transition_dsc_t fade;
	static bool ready = false;
	if (!ready) {
		lv_style_transition_dsc_init(&fade, props, lv_anim_path_linear, 40, 0, nullptr);
		ready = true;
	}
	lv_obj_set_style_transition(row, &fade, LV_PART_MAIN);
	lv_obj_add_flag(row, LV_OBJ_FLAG_USER_1); /* what `onContactStarted` looks for */
}

/* ---------------------------------------------------------------------------------- the input --- */

namespace {

void onFieldTap(lv_event_t *event)
{
	lv_obj_t *field = (lv_obj_t *)lv_event_get_current_target(event);
	lv_textarea_set_password_mode(field, !lv_textarea_get_password_mode(field));
}

}  // namespace

InputView buildInput(lv_obj_t *parent, const char *back_text, const char *placeholder)
{
	InputView view;
	view.page = makePage(parent);

	view.cancel = makeBackButton(view.page, back_text, nullptr);

	view.field = lv_textarea_create(view.page);
	/* `set_one_line` before `set_size`: it sets the height to `LV_SIZE_CONTENT` itself, so called
	 * afterwards it undoes the height. */
	lv_textarea_set_one_line(view.field, true);
	lv_obj_set_pos(view.field, INPUT_FIELD_X, HEADER_Y);
	lv_obj_set_size(view.field, INPUT_FIELD_W, HEADER_H);
	lv_textarea_set_placeholder_text(view.field, placeholder);
	/*
	 * A middle dot, asked for by name, because LVGL will not choose it on its own.
	 *
	 * `lv_textarea_get_password_bullet` asks the *font* whether it carries U+2022 and quietly returns
	 * "*" when it does not, so the masked field came out as a row of asterisks, which on this glass
	 * read as ragged and hard to count.
	 */
	lv_textarea_set_password_bullet(view.field, "•");
	/*
	 * The character shows for a moment and then becomes a dot, and the moment is short. LVGL's default
	 * is 1500 ms, reported on this panel as a glyph that looks wrong for most of a second. Tapping the
	 * field is the considered way to read the whole thing back.
	 */
	lv_textarea_set_password_show_time(view.field, 400);
	lv_obj_set_style_text_font(view.field, type::heading(), LV_PART_MAIN);
	lv_obj_set_style_text_color(view.field, hex(colour::ink), LV_PART_MAIN);
	lv_obj_set_style_bg_color(view.field, hex(colour::raised), LV_PART_MAIN);
	lv_obj_set_style_bg_opa(view.field, LV_OPA_COVER, LV_PART_MAIN);
	lv_obj_set_style_border_color(view.field, hex(colour::edge), LV_PART_MAIN);
	lv_obj_set_style_border_width(view.field, 1, LV_PART_MAIN);
	lv_obj_set_style_radius(view.field, radius::sm, LV_PART_MAIN);
	lv_obj_set_style_pad_hor(view.field, space::md, LV_PART_MAIN);
	lv_obj_set_style_pad_ver(view.field, (HEADER_H - 2 - lv_font_get_line_height(type::heading())) / 2,
	                         LV_PART_MAIN);
	lv_obj_set_style_text_color(view.field, hex(colour::ink_faint), LV_PART_TEXTAREA_PLACEHOLDER);
	lv_obj_add_event_cb(view.field, onFieldTap, LV_EVENT_SHORT_CLICKED, nullptr);

	view.subtitle = makeLabel(view.page, type::body(), colour::ink_dim, INSET, INPUT_SUB_Y, SAFE_W,
	                          LV_TEXT_ALIGN_LEFT);
	lv_label_set_long_mode(view.subtitle, LV_LABEL_LONG_DOT);
	lv_label_set_text(view.subtitle, "");

	view.keyboard = pulse_keypad::create(view.page, view.field);
	lv_obj_set_pos(view.keyboard, INPUT_KB_X, INPUT_KB_Y);
	lv_obj_set_size(view.keyboard, INPUT_KB_W, INPUT_KB_H);
	/* The size changed after the map was laid out, so lay it out again at the real size. */
	pulse_keypad::reset(view.keyboard, nullptr);
	return view;
}

/* --------------------------------------------------------------------------------- the charge --- */

namespace {

/* The graphics inside the 132x36 chip. The shell is 34x18, which is the smallest a battery outline
 * can be drawn at and still read as one from across a room, and the rest of the chip is the touch
 * target and the number. */
constexpr int32_t BATTERY_SHELL_W = 34;
constexpr int32_t BATTERY_SHELL_H = 18;
constexpr int32_t BATTERY_SHELL_Y = (BATTERY_H - BATTERY_SHELL_H) / 2; /* 9 */
constexpr int32_t BATTERY_CAP_W = 3;
constexpr int32_t BATTERY_CAP_H = 8;
constexpr int32_t BATTERY_FILL_INSET = 3;
constexpr int32_t BATTERY_FILL_W = BATTERY_SHELL_W - 2 * BATTERY_FILL_INSET; /* 28 */
constexpr int32_t BATTERY_FILL_H = BATTERY_SHELL_H - 2 * BATTERY_FILL_INSET; /* 12 */
constexpr int32_t BATTERY_TEXT_X = BATTERY_SHELL_W + BATTERY_CAP_W + space::sm; /* 45 */
constexpr int32_t BATTERY_TEXT_W = BATTERY_W - BATTERY_TEXT_X;                  /* 87 */

/*
 * What colour the charge is, which is a meaning and not a level.
 *
 * Charging is `accent` — the palette's "something is happening" — and outranks the level, because a
 * unit at 8% on a cable is not a problem and must not wear the colour of one. Below that it is the
 * two thresholds anybody would expect, and above them it is `ink_dim`: the charge is metadata about
 * the reading, not the reading, and a green battery on every screen would be a permanent piece of
 * good news competing with the number the panel is actually for.
 */
Tone batteryTone(const BatteryCopy &copy)
{
	if (copy.charging) return Tone::Accent;
	if (copy.percent < 0) return Tone::Quiet;
	if (copy.percent <= 10) return Tone::Bad;
	if (copy.percent <= 25) return Tone::Warn;
	return Tone::Quiet;
}

}  // namespace

namespace {

/*
 * The icon sits just left of the words, wherever the words end up.
 *
 * The text is right-aligned in the chip, so it hugs the panel edge the chip is anchored to, and the
 * icon used to stay at the chip's left edge. A reading as short as "87%" then had most of the text
 * area's 87 px between the battery and its number, and Ryan reported the two as too far apart. So
 * after each change of text the icon moves to `BATTERY_ICON_GAP` from where the text starts.
 */
constexpr int32_t BATTERY_ICON_GAP = space::xs + 2;

void placeBatteryIcon(const BatteryView &view, const char *text)
{
	const int32_t textW =
	    lv_text_get_width(text, (uint32_t)strlen(text), type::caption(), 0);
	int32_t x = BATTERY_W - textW - BATTERY_ICON_GAP - BATTERY_CAP_W - BATTERY_SHELL_W;
	if (x < 0) x = 0;
	lv_obj_set_x(view.shell, x);
	lv_obj_set_x(view.cap, x + BATTERY_SHELL_W);
	lv_obj_set_x(view.fill, x + BATTERY_FILL_INSET);
}

}  // namespace

BatteryView buildBattery(lv_obj_t *parent, int32_t x, int32_t y)
{
	BatteryView view;
	view.chip = lv_obj_create(parent);
	lv_obj_set_pos(view.chip, x, y);
	lv_obj_set_size(view.chip, BATTERY_W, BATTERY_H);
	lv_obj_set_style_bg_opa(view.chip, LV_OPA_TRANSP, LV_PART_MAIN);
	lv_obj_set_style_border_width(view.chip, 0, LV_PART_MAIN);
	lv_obj_set_style_radius(view.chip, radius::sm, LV_PART_MAIN);
	lv_obj_set_style_pad_all(view.chip, 0, LV_PART_MAIN);
	lv_obj_remove_flag(view.chip, LV_OBJ_FLAG_SCROLLABLE);
	lv_obj_set_scrollbar_mode(view.chip, LV_SCROLLBAR_MODE_OFF);
	/*
	 * Clickable, unlike every other layer this file makes.
	 *
	 * `makePage` goes out of its way *not* to be a target, because the ambient screen's whole gesture
	 * is that the panel is the button. This is the deliberate exception: a chip that swallows the
	 * touches landing on it is exactly what keeps a hold on the battery from also being a hold
	 * anywhere on the glass, which is what `pulse_wifi` already uses to open setup. Two duration
	 * gestures on one surface would be a race; two duration gestures on two surfaces are two
	 * gestures.
	 */
	lv_obj_add_flag(view.chip, LV_OBJ_FLAG_CLICKABLE);
	/* A press has to be visible: it is the only feedback that a hold has started at all, and this one
	 * is on a target somebody is holding for over a second. */
	lv_obj_set_style_bg_color(view.chip, hex(colour::raised), LV_PART_MAIN | LV_STATE_PRESSED);
	lv_obj_set_style_bg_opa(view.chip, LV_OPA_COVER, LV_PART_MAIN | LV_STATE_PRESSED);

	view.shell = lv_obj_create(view.chip);
	lv_obj_set_pos(view.shell, 0, BATTERY_SHELL_Y);
	lv_obj_set_size(view.shell, BATTERY_SHELL_W, BATTERY_SHELL_H);
	lv_obj_set_style_bg_opa(view.shell, LV_OPA_TRANSP, LV_PART_MAIN);
	lv_obj_set_style_border_color(view.shell, hex(colour::ink_faint), LV_PART_MAIN);
	lv_obj_set_style_border_width(view.shell, 2, LV_PART_MAIN);
	lv_obj_set_style_radius(view.shell, 4, LV_PART_MAIN);
	lv_obj_set_style_pad_all(view.shell, 0, LV_PART_MAIN);
	lv_obj_remove_flag(view.shell, LV_OBJ_FLAG_SCROLLABLE);
	lv_obj_remove_flag(view.shell, LV_OBJ_FLAG_CLICKABLE);

	view.cap = makeRule(view.chip, BATTERY_SHELL_W, BATTERY_SHELL_Y + (BATTERY_SHELL_H - BATTERY_CAP_H) / 2,
	                    BATTERY_CAP_W, colour::ink_faint);
	lv_obj_set_height(view.cap, BATTERY_CAP_H);
	lv_obj_set_style_radius(view.cap, 1, LV_PART_MAIN);

	/* A child of the chip and not of the shell, because the shell's 2px border would otherwise eat
	 * two of the twelve pixels this has to show a level in. */
	view.fill = makeRule(view.chip, BATTERY_FILL_INSET, BATTERY_SHELL_Y + BATTERY_FILL_INSET,
	                     BATTERY_FILL_W, colour::ink_dim);
	lv_obj_set_height(view.fill, BATTERY_FILL_H);
	lv_obj_set_style_radius(view.fill, 2, LV_PART_MAIN);

	view.text = makeLabel(view.chip, type::caption(), colour::ink_faint, BATTERY_TEXT_X, 0,
	                      BATTERY_TEXT_W, LV_TEXT_ALIGN_RIGHT);
	lv_obj_set_style_pad_top(view.text, (BATTERY_H - 19) / 2, LV_PART_MAIN);
	lv_label_set_text(view.text, "");

	lv_obj_add_flag(view.chip, LV_OBJ_FLAG_HIDDEN);
	return view;
}

void applyBattery(const BatteryView &view, const BatteryCopy &copy)
{
	if (view.chip == nullptr) return;
	showIf(view.chip, copy.show);
	if (!copy.show) return;

	const uint32_t tone = toneColour(batteryTone(copy));
	lv_obj_set_style_bg_color(view.fill, hex(tone), LV_PART_MAIN);
	lv_obj_set_style_text_color(view.text, hex(tone), LV_PART_MAIN);

	/*
	 * The level, clamped, and never rounded up to a bar that is not there.
	 *
	 * A cell at 2% gets one pixel rather than none, because a battery outline with nothing in it and
	 * a battery outline with a sliver in it are different facts and the panel should be able to say
	 * both. Above that it is integer arithmetic on 28 pixels, which is a little over three percent a
	 * pixel and is as much resolution as this readout claims to have.
	 */
	int32_t fill = 0;
	if (copy.percent > 0) {
		fill = (BATTERY_FILL_W * (int32_t)copy.percent) / 100;
		if (fill < 1) fill = 1;
		if (fill > BATTERY_FILL_W) fill = BATTERY_FILL_W;
	}
	lv_obj_set_width(view.fill, fill);
	showIf(view.fill, fill > 0);

	/*
	 * What the chip says in words, in the order of how much the reader can rely on it.
	 *
	 * A percentage from the PMU's own gauge is the good case. A percentage this firmware derived from
	 * a voltage curve wears a `~`, because AGENTS.md's worst failure mode is a plausible number that
	 * is not the number it claims to be and an interpolated state of charge is exactly that if it is
	 * printed like a measurement. With no cell fitted there is no percentage to have and the chip
	 * says what is actually true — the unit is running off the cable.
	 */
	char text[16];
	if (copy.percent >= 0) {
		snprintf(text, sizeof(text), "%s%s%d%%", copy.charging ? "chg " : "",
		         copy.estimated ? "~" : "", (int)copy.percent);
	} else if (copy.millivolts != 0) {
		snprintf(text, sizeof(text), "%u.%02uV", (unsigned)(copy.millivolts / 1000u),
		         (unsigned)((copy.millivolts % 1000u) / 10u));
	} else if (copy.usb) {
		snprintf(text, sizeof(text), "USB");
	} else {
		snprintf(text, sizeof(text), "--");
	}
	lv_label_set_text(view.text, text);
	placeBatteryIcon(view, text);
}

}  // namespace pulse_design
