#ifndef ANCHOR_PULSE_DESIGN_H
#define ANCHOR_PULSE_DESIGN_H

#include <lvgl.h>

#include "pulse_palette.h"

/*
 * The design system for this firmware: one palette, one spacing scale, one type scale, and the four
 * shapes of screen this device has.
 *
 * ## Why this file exists
 *
 * It was asked for by name — "make a nice design system for all of this to make everything better,
 * the not set up is weirdly to the right with a lot of blank space" — and that second clause is the
 * evidence for the first. Every state this panel could be in with no data was drawn as *a reading
 * with one row filled*: the status word landed in the right-aligned 40px value column at x=123 and
 * three empty label/value pairs sat under it, leaving about 250px of dead panel. Measured from the
 * simulator's own tree dump before any of this was written:
 *
 *     label  (123, 86) 203x44   "not set up"
 *     label  ( 22,178) 101x24   ""
 *     label  (123,164) 203x44   ""
 *     label  ( 22,396) 304x18   "type a network on the glass"
 *
 * A status is not a reading with blanks in it. It is a different kind of screen, and the fix is not a
 * nudged coordinate — it is for this firmware to have *kinds of screen* at all, so that a state gets
 * the layout a state wants rather than inheriting a portfolio's.
 *
 * ## What was actually duplicated
 *
 * Eleven colour constants existed twice, verbatim, in `pulse_ui.cpp` and `pulse_wifi.cpp`, under a
 * comment that admitted it: "they are copied rather than shared because `pulse_ui.h` deliberately
 * exposes a layout and a reading, not a theme". That reasoning was sound about `pulse_ui.h` and wrong
 * about the conclusion — the answer to "the layout header should not also be the theme" is a theme
 * header, which is this one. The palette below is byte-identical to both copies; unifying it changed
 * no pixel, which is the point. What it buys is that the next screen cannot join with a *nearly*
 * matching grey.
 *
 * The same argument covers the numbers. Both files were full of one-off pixels — 10, 12, 14, 22, 8,
 * 6, 18 — each individually defensible and collectively a layout nobody could hold in their head. A
 * screen now composes from steps, and a step has a name.
 *
 * ## Two constraints from the hardware, and they are not style
 *
 *  1. **`INSET` is 20 because the corners of this panel are not on the glass.** The framebuffer is a
 *     full 368x448 rectangle and the display is a rounded one. This clearance has now been measured
 *     by eye three separate times in this repository — `sensors/sensors.ino` at 20, `svg.gridMetrics`
 *     at 4.5% of the short side (17 here), and `pulse_wifi.cpp` at 12 and then 20 after the "Wi-Fi"
 *     heading came out clipped — which is precisely the kind of finding AGENTS.md says must live
 *     where the next driver will look. It lives here now, and `docs/devices-esp32.md` has it under
 *     its own heading. Nothing this file positions goes outside the safe rectangle.
 *  2. **The type scale starts at 16 and nothing on this panel is smaller.** This is an ambient
 *     display read from across a room, not a phone held at 30 cm; the reading's values are 40px on
 *     purpose and Ryan asked, once, for everything to go a size up. A scale whose bottom step is
 *     legible from the doorway is how that stops being a thing somebody has to remember.
 *
 * ## What this is not
 *
 * It is not a theme the host can send down the cable. `pulse_ui.h` argues at length that a device
 * holding its own palette is a real cost — an Omarchy desktop whose theme changed now disagrees with
 * the panel below it — and that cost is unchanged by writing the palette down once instead of twice.
 * When a host *is* attached and can send colours, this file is the one place that has to learn how.
 */
namespace pulse_design {

/* ---------------------------------------------------------------------------------- the panel --- */

constexpr int32_t PANEL_W = 368;
constexpr int32_t PANEL_H = 448;

/* The corner clearance; see the header comment. Everything below is positioned against the safe
 * rectangle this defines, not against the panel. */
constexpr int32_t INSET = 20;
constexpr int32_t SAFE_W = PANEL_W - 2 * INSET; /* 328 */
constexpr int32_t SAFE_H = PANEL_H - 2 * INSET; /* 408 */

/* ---------------------------------------------------------------------------------- the colour -- */

/*
 * Tokyo Night, named by the job each colour does rather than by what it looks like.
 *
 * The values were sampled from the design target rather than typed from memory —
 * `magick review/devices/pulse-amoled.png -crop 368x448+20+20 -colors 12 -format %c histogram:`,
 * where the +20 drops the bezel the review renderer draws. On 2026-09-26 the design pass moved four
 * of them: the ground, surface, raised and edge greys went darker, towards the black an AMOLED does
 * not light, and `ink_dim` and `ink_faint` went lighter, because `ink_dim` measured 3.0:1 on the old
 * ground and it carries whole sentences ("Tap me to set it up."), where AA asks 4.5:1. The accents
 * are unchanged. What changed earlier is that they are now called `ink` and `ink_dim` instead of `TEXT` and `MUTED`, which
 * matters for the one decision this palette keeps getting wrong: `warn` was `bad` for a render,
 * so the word "open" on a network row read as an error when an open network is a perfectly joinable
 * network that happens to carry no encryption. A role named for its meaning is harder to misuse than
 * a role named for its hue.
 */
/* `colour::ground` through `colour::warn` are in pulse_palette.h, generated from the `--pulse-*`
 * tokens in theme/tokens.css by scripts/device-theme.ts. Change a colour there, not here. */

/*
 * A tone is a meaning. The colour is looked up from it.
 *
 * Call sites say `Tone::Bad` and not `colour::bad`, so that a screen never has to decide what shade
 * a failure is — and so that the one place which decides can be changed without a grep.
 */
enum class Tone : uint8_t {
	Ink,     /* the default: this is text, read it */
	Quiet,   /* secondary */
	Accent,  /* something is happening */
	Good,    /* it worked, or it is up */
	Bad,     /* it failed, or it is down */
	Warn,    /* it is not wrong, but notice it */
};

uint32_t toneColour(Tone tone);

/* A signed number's tone, from the sign its producer already decided. Not a re-parse of the string:
 * a second opinion about whether a number is negative is a second place for it to be wrong. */
inline Tone toneForSign(int sign)
{
	return sign > 0 ? Tone::Good : (sign < 0 ? Tone::Bad : Tone::Ink);
}

/* --------------------------------------------------------------------------------- the spacing -- */

/*
 * Six steps, and `lg` is also the safe inset.
 *
 * That coincidence is deliberate rather than lucky: the corner clearance is the outermost gap on
 * every screen, so making it a *step* rather than a special number means the gutter, the gap under a
 * heading and the space beside a button are all the same rhythm. Everything in this firmware is one
 * of these six, and a layout that wants a seventh is a layout that should be questioned.
 */
namespace space {
constexpr int32_t xs = 4;   /* a hairline gap: between a value and the rule under it */
constexpr int32_t sm = 8;   /* between two things that belong together */
constexpr int32_t md = 12;  /* between two things in a row */
constexpr int32_t lg = 20;  /* the gutter, and the gap under a heading */
constexpr int32_t xl = 32;  /* between sections */
constexpr int32_t xxl = 52; /* around the one thing a screen is about */
}  // namespace space

/* Three radii, matched to what they round: a key, a field, a card. */
namespace radius {
constexpr int32_t sm = 10;
/* 12 and not more: the chooser list clips its rows to this radius through a layer this many rows tall
 * and the list's full width, and at 14 that layer (18,368 bytes) no longer fit the pool during the
 * crowded Wi-Fi scan, which has about 18 KB to spare. */
constexpr int32_t md = 12;
constexpr int32_t lg = 20;
}  // namespace radius

/* ------------------------------------------------------------------------------------ the type -- */

/*
 * Nine steps, named for what they are for, every one of them a Montserrat face `lv_conf.h` already
 * carries — a tenth would be flash spent, so the scale is the list of faces and the list of faces is
 * the scale.
 *
 * The bottom is 16 and that is the constraint from the hardware, not a preference: this panel is
 * read from across a room. LVGL's own `LV_FONT_DEFAULT` is still Montserrat 14 because anything that
 * renders text without being told a font needs one; nothing in this firmware asks for it.
 *
 * `shout` and `display` are for short strings with a lot of room: the ambient readout's big values,
 * and the keypad's group labels and chosen letters. A future screen of prose should reach for `hero`
 * at most.
 */
namespace type {
inline const lv_font_t *caption() { return &lv_font_montserrat_16; } /* a footer, a row's metadata */
inline const lv_font_t *label() { return &lv_font_montserrat_18; }   /* a hint, a small button */
inline const lv_font_t *body() { return &lv_font_montserrat_20; }    /* a sentence, at arm's length */
inline const lv_font_t *subhead() { return &lv_font_montserrat_22; } /* what labels a big number */
inline const lv_font_t *heading() { return &lv_font_montserrat_24; } /* a keyboard key, a field */
inline const lv_font_t *title() { return &lv_font_montserrat_28; }   /* what a screen is called */
inline const lv_font_t *shout() { return &lv_font_montserrat_32; }   /* a keypad group */
inline const lv_font_t *hero() { return &lv_font_montserrat_40; }    /* the number, and the state */
inline const lv_font_t *display() { return &lv_font_montserrat_48; } /* a keypad letter */
}  // namespace type

/* ------------------------------------------------------------------------------- the primitives - */

lv_color_t hex(uint32_t rgb);

/*
 * Write a label only when its words change, and say whether they did.
 *
 * `lv_label_set_text` invalidates the label every time it is called, whatever it is handed, and an
 * invalidated label is a refresh: a render into the draw buffer and a blit to the panel. Called from
 * a 500 ms beat with the same string, that is a panel that never goes idle — which is what the
 * battery chip, Explore and the companion's caption were doing. Compare first; it costs a `strcmp`.
 */
bool setTextIfChanged(lv_obj_t *label, const char *text);

/* The same rule for the two other things a refresh beat touches: a flag and a style colour. Both
 * LVGL setters invalidate unconditionally. */
void showIfChanged(lv_obj_t *obj, bool show);
void setTextColourIfChanged(lv_obj_t *label, uint32_t rgb);

/*
 * A label that does not move when its text does.
 *
 * `lv_label` sizes itself to its content by default, so a right-aligned value would re-anchor every
 * time the number got a digit longer — on a screen showing money, a column that jitters. Pinning the
 * width and letting the text align inside it is what keeps `$3,299` and `$48,214` on one right edge,
 * and it is also the whole of the fifth Wi-Fi bug's fix: Arduino_GFX *wrapped* a 32-character SSID
 * onto the top row of the keyboard, and the old module's answer was a character budget computed per
 * call site — a different guess about a different string in three places, wrong in all three.
 */
lv_obj_t *makeLabel(lv_obj_t *parent, const lv_font_t *font, uint32_t colour, int32_t x, int32_t y,
                    int32_t width, lv_text_align_t align);

/* The same, for a label a flex container places. No x/y: the container decides. */
lv_obj_t *makeFlowLabel(lv_obj_t *parent, const lv_font_t *font, uint32_t colour, int32_t width,
                        bool wrap);

lv_obj_t *makeButton(lv_obj_t *parent, int32_t x, int32_t y, int32_t w, int32_t h, const char *text,
                     const lv_font_t *font, lv_obj_t **label_out = nullptr);

/* A full-panel layer. Transparent, so the screen's own ground shows through and exactly one object in
 * the tree paints a background. Not clickable, so a gesture attached to the frame underneath still
 * sees the touch — the ambient screen's "the whole panel is the button" depends on that. */
lv_obj_t *makePage(lv_obj_t *parent);

/* A one-pixel rule, as a filled rectangle rather than `lv_line` — a widget this build does not
 * enable, for a mark that is a rectangle. */
lv_obj_t *makeRule(lv_obj_t *parent, int32_t x, int32_t y, int32_t w, uint32_t colour = colour::edge);

/* The card a reading sits on. */
lv_obj_t *makeSurface(lv_obj_t *parent, int32_t x, int32_t y, int32_t w, int32_t h);

/* Paint a screen's ground and stop it scrolling. An `lv_obj` is a scroll container by default, so a
 * child one pixel past the edge silently turns a readout into a thing that can be dragged — on a
 * panel with a finger on it, a screen that slides away when somebody brushes it. */
void paintGround(lv_obj_t *screen);

/* ------------------------------------------------------------------------------ the archetypes -- */

/*
 * Four shapes of screen, and every screen in this firmware is one of them.
 *
 * Each is a builder that returns the objects it made, rather than a widget that owns behaviour. That
 * split is the same seam `pulse_ui.h` already argues for about touch: the thing that draws should
 * not also be the place product decisions accumulate. So `buildChooser` gives you a header with Back
 * and at most one action beside the title, and has no opinion about what they do; `pulse_wifi.cpp`
 * decides that the action rescans.
 */

/*
 * **Reading** — one subject, one number that dominates, and three facts that support it.
 *
 * Laid out against coordinates rather than through a flex container, and that is still right: a
 * title, four values and a footer is not a layout problem, it is a handful of y-coordinates, and the
 * failure being guarded against is a value running into its label — which is checked by looking at
 * the render, not by trusting a solver.
 *
 * ## Why this stopped being four identical rows
 *
 * It was four rows of 22px label and 40px value, all the same weight, and the agent that built this
 * file flagged the consequence without fixing it: *"'Source / trending' still wears 40px type for
 * the least important fact"*. On the trending screen that put a token's **price** and the literal
 * word **"trending"** in the same face, the same colour and the same column — so a panel glanced at
 * from across a room offered four equally loud things and no way to tell which one it was about.
 * A hierarchy that says everything is important says nothing is.
 *
 * So the four rows are now four **slots in rank order**, and the scale does the work:
 *
 *   slot 0  the lead. Its label becomes a letter-spaced eyebrow *above* it and its value is set at
 *           48px, left-aligned on the card's own margin — a statement, not a table row.
 *   slot 1  the second voice. Still a label/value row, at 32px against a 22px label.
 *   slot 2  a supporting fact, at 22px against an 18px label.
 *   slot 3  the same, and last.
 *
 * 48 / 32 / 22 is a real ratio rather than three adjacent steps, which is what makes the lead read
 * as the subject of the screen at a distance where the smaller rows are still only shapes.
 *
 * ## Slots are not rows, and that is the point
 *
 * **Which row leads is a question about the data, not about the layout.** A portfolio reading and a
 * trending reading are the same archetype with different content, and the fact that matters most is
 * not in the same position in both — a portfolio leads with its total, and a trending token may
 * reasonably lead with its move rather than its price. So the composer says which row goes in which
 * slot (`pulse_ui::Reading::lead` and `::second`) and this file lays out whatever it is handed. The
 * alternative — an archetype that decides row 0 is always the important one — is the same mistake
 * the labels made before they travelled with their values: a layout deciding what a number means.
 *
 * Slots 1-3 keep the right-aligned value column, so three numbers of different widths still form a
 * column under one edge.
 */
struct ReadingView {
	lv_obj_t *page = nullptr;
	lv_obj_t *card = nullptr;
	lv_obj_t *title = nullptr;
	/* Indexed by *slot* — visual rank — and not by the caller's row order. */
	lv_obj_t *slot_label[4] = {nullptr, nullptr, nullptr, nullptr};
	lv_obj_t *slot_value[4] = {nullptr, nullptr, nullptr, nullptr};
	/* The two rules that separate the three weights. Nothing outside this file touches them; they are
	 * held so a future screen can hide one. */
	lv_obj_t *divider[2] = {nullptr, nullptr};
	lv_obj_t *footer = nullptr;
};
ReadingView buildReading(lv_obj_t *parent);

/* Fill one slot. Goes through here rather than through `lv_label_set_text` at the call site because
 * the value's *face* depends on both its rank and its length — see `valueFont` — and a caller
 * setting the text without the font would silently reintroduce the truncated price this fixed. */
void setReadingSlot(const ReadingView &view, int slot, const char *label, const char *value,
                    Tone tone);

/*
 * **Status** — one state, said plainly, with what to do about it.
 *
 * The archetype Ryan's complaint asked for. No card: a status is the *device* speaking rather than a
 * widget reporting, so it is full-bleed on the ground colour, which also removes the framed
 * rectangle that made the blank space look like a reading that failed to fill in.
 *
 * Composed by a flex column centred on its main axis, which is the one place in this firmware a
 * solver earns its keep. The slots are optional — a joining screen has no note, an ambient one has
 * no buttons — and a fixed y per slot would leave exactly the dead panel this replaced. Hidden
 * children are skipped by LVGL's flex, so an unused slot costs no space at all and the block stays
 * centred whether it holds three lines or six.
 *
 *   eyebrow   what this is about, small and dim: WI-FI, TRENDING
 *   headline  the state itself, in the largest type that fits it, in its tone
 *   bar       a short rule in the same tone — the colour again, for somebody across the room
 *   detail    what to do about it, or what is being waited for
 *   support   what the layer underneath said, quieter
 *   actions   buttons, when there are any
 *   note      provenance: an age, a reason, a coordinate
 */
struct StatusView {
	lv_obj_t *page = nullptr;
	lv_obj_t *eyebrow = nullptr;
	lv_obj_t *headline = nullptr;
	lv_obj_t *bar = nullptr;
	lv_obj_t *detail = nullptr;
	lv_obj_t *support = nullptr;
	lv_obj_t *actions = nullptr;
	lv_obj_t *note = nullptr;
};

/* What a status says. Every field may be empty, and an empty field is not drawn. */
struct StatusCopy {
	const char *eyebrow = "";
	const char *headline = "";
	Tone tone = Tone::Ink;
	const char *detail = "";
	const char *support = "";
	const char *note = "";
};

/* How tall a button in that row is, and how wide two of them are side by side. Exported because the
 * caller makes the buttons: the archetype has no opinion about how many there are. A finger-sized
 * target, like every other target on the glass (`TOUCH_MIN` below). */
constexpr int32_t STATUS_ACTION_H = 96;
constexpr int32_t STATUS_ACTION_PAIR_W = (SAFE_W - space::md) / 2; /* 158 */

/* `with_actions` reserves a row for buttons the caller adds to `StatusView::actions`, which is a flex
 * row. Without it the row is never created and never takes space. */
StatusView buildStatus(lv_obj_t *parent, bool with_actions = false);
void applyStatus(const StatusView &view, const StatusCopy &copy);

/* ------------------------------------------------------------------------------- the touch grid - */

/*
 * Every touch target is big enough for a finger, and every screen has the same three parts.
 *
 * The panel is 368x448 on a 1.8 inch diagonal, about 320 px per inch, so the 44 px buttons this
 * firmware used to draw were 3.5 mm tall: well under the 7 to 9 mm a fingertip covers. Ryan's report
 * was "the buttons are small and hard to use". 96 px is 7.6 mm. docs/os.md has the rules; these are
 * the numbers, and the simulator fails any scenario that draws a target smaller than them
 * (`--allow-small-targets` is the escape hatch, used by no scenario).
 *
 *   - A target is at least `TOUCH_MIN` in both directions; Back is at least `BACK_W` x `BACK_H`.
 *   - At most `TOUCH_MAX_TARGETS` targets besides Back on a screen, `TOUCH_GAP` apart.
 *   - A screen is a header (Back at the top left, the title beside it), the content, and at most one
 *     primary action, full width at the bottom, accent with ground-coloured text.
 *
 * The one exception is the keypad, where a passphrase needs more keys than four; its keys are as big
 * as the panel allows (104x69) and it says so where it is built.
 */
constexpr int32_t TOUCH_MIN = 96;
constexpr int32_t TOUCH_GAP = space::md; /* 12 */
constexpr int32_t TOUCH_MAX_TARGETS = 4;

constexpr int32_t BACK_W = TOUCH_MIN;
constexpr int32_t BACK_H = 72;
constexpr int32_t HEADER_Y = INSET;
constexpr int32_t HEADER_H = BACK_H;
/* Where a header's title starts and how wide it may run, beside Back. */
constexpr int32_t HEADER_TITLE_X = INSET + BACK_W + TOUCH_GAP;       /* 128 */
constexpr int32_t HEADER_TITLE_W = PANEL_W - INSET - HEADER_TITLE_X; /* 220 */

/* The content area under a header, and the primary action's row at the bottom of it. */
constexpr int32_t CONTENT_Y = HEADER_Y + HEADER_H + TOUCH_GAP; /* 104 */
constexpr int32_t CONTENT_BOTTOM = PANEL_H - INSET;            /* 428 */
constexpr int32_t CONTENT_H = CONTENT_BOTTOM - CONTENT_Y;      /* 324 */
constexpr int32_t PRIMARY_H = TOUCH_MIN;
constexpr int32_t PRIMARY_Y = CONTENT_BOTTOM - PRIMARY_H; /* 332 */

/* Two targets side by side, and a 2x2 grid of tiles filling the whole content area. */
constexpr int32_t HALF_W = (SAFE_W - TOUCH_GAP) / 2;      /* 158 */
constexpr int32_t GRID_H = (CONTENT_H - TOUCH_GAP) / 2;   /* 156 */

/* A swipe that starts this close to the left edge and travels right is Back, on any screen that
 * calls `attachBackSwipe`. */
constexpr int32_t EDGE_SWIPE = 32;

/* What the simulator looks for to hold Back, and a header's one action beside the title, to the
 * header's height (`BACK_W` x `BACK_H`) instead of `TOUCH_MIN` square. Back is not counted against
 * `TOUCH_MAX_TARGETS`; a header action is. */
constexpr lv_obj_flag_t BACK_FLAG = LV_OBJ_FLAG_USER_2;
constexpr lv_obj_flag_t HEADER_FLAG = LV_OBJ_FLAG_USER_3;

/* A raised button that fills a target, with the hit area grown a little the way `makeButton`'s is. */
lv_obj_t *makeBackButton(lv_obj_t *parent, const char *text, lv_event_cb_t on_back,
                         void *user_data = nullptr);

/*
 * **Header**: Back at the top left, the title beside it, and an optional line under the title.
 *
 * The title is one line, cut with dots; a subtitle moves it up so both fit beside Back. `action`
 * is an optional second header button at the top right (`TOUCH_MIN` x `BACK_H`), which narrows the
 * title to the gap between the two.
 */
struct HeaderView {
	lv_obj_t *back = nullptr;
	lv_obj_t *title = nullptr;
	lv_obj_t *subtitle = nullptr;
	lv_obj_t *action = nullptr;
	lv_obj_t *action_label = nullptr;
};
HeaderView buildHeader(lv_obj_t *parent, const char *back_text, const char *title, lv_event_cb_t on_back,
                       void *user_data = nullptr, const char *action = nullptr);
void setHeader(const HeaderView &view, const char *title, const char *subtitle);

/* The one primary action on a screen: full width at the bottom, accent, ground-coloured words. */
lv_obj_t *makePrimary(lv_obj_t *parent, const char *text, lv_event_cb_t on_tap, lv_obj_t **label_out = nullptr,
                      void *user_data = nullptr);

/* Fill a button with the accent and set its words in the ground colour, the primary look. */
void makeLoud(lv_obj_t *button, lv_obj_t *label);

/*
 * Icons drawn as strokes, after the Lucide set the Cardputer's launcher uses, so a place has the
 * same picture on both units. Drawn by a draw callback on a plain object: no canvas, no PSRAM, no
 * font coverage to trust. The stroke takes the object's text colour.
 */
enum class Icon : uint8_t { None, Anchor, Play, Market, Me, Settings };
lv_obj_t *makeIcon(lv_obj_t *parent, Icon icon, int32_t size, uint32_t colour);

/*
 * **Tile**: a pressable card with a picture, a name and a line under it, centred. The home grid,
 * each place's choices and Settings are all tiles, so a thing you can press looks the same wherever
 * it is. `icon` wins over `symbol` (an `LV_SYMBOL_*` string) when both are given; either may be absent.
 */
struct TileView {
	lv_obj_t *button = nullptr;
	lv_obj_t *icon = nullptr;
	lv_obj_t *name = nullptr;
	lv_obj_t *detail = nullptr;
};
TileView makeTile(lv_obj_t *parent, int32_t x, int32_t y, int32_t w, int32_t h, Icon icon,
                  const char *symbol, const char *name, const char *detail, lv_event_cb_t on_tap,
                  void *user_data = nullptr);

/*
 * Back by swiping right from the left edge, as well as by the button.
 *
 * LVGL raises `LV_EVENT_GESTURE` on whatever was pressed and bubbles it to the screen; this listens
 * there and acts only when the press began within `EDGE_SWIPE` of the left edge, so a sideways flick
 * across the face picker or the wheel still belongs to them. `on_back` gets an event whose user data
 * is `user_data`, the same callback the Back button uses.
 */
void attachBackSwipe(lv_obj_t *screen, lv_event_cb_t on_back, void *user_data = nullptr);

/*
 * **Chooser**: a header with Back (and an optional action at its right), a line of context, and a
 * scrolling list of finger-sized rows.
 *
 * The list scrolls and its scrollbar is always on rather than fading, because the scrollbar is the
 * only thing that tells somebody a seventh network exists: the fix for a list that silently held
 * entries nobody could reach.
 */
struct ChooserView {
	lv_obj_t *page = nullptr;
	HeaderView header;
	lv_obj_t *title = nullptr; /* `header.title`, for callers that only set the words */
	lv_obj_t *subtitle = nullptr;
	lv_obj_t *list = nullptr;
};
ChooserView buildChooser(lv_obj_t *parent, const char *back_text, const char *title, lv_event_cb_t on_back,
                         const char *action = nullptr);

/* Where a chooser's list starts and ends when the subtitle is one line. */
constexpr int32_t CHOOSER_LIST_TOP = CONTENT_Y + 32;                 /* 136 */
constexpr int32_t CHOOSER_LIST_SPAN = CONTENT_BOTTOM - CHOOSER_LIST_TOP; /* 292 */

/* Style one row of a chooser's list: at least `TOUCH_MIN` tall. Called per row because the list is
 * rebuilt from data. */
void styleChooserRow(lv_obj_t *row);

/* Light a list row only after a short rest or on a tap, so a swipe never flashes the row it started
 * on. Rows in a `buildChooser` list only: the input-device callbacks that drive it start there. */
void delayPressHighlight(lv_obj_t *row);

/* False when the current press stopped a coasting list or a list scrolled during it. A list row's
 * click handler returns early on false. Chooser lists built by `buildChooser` are watched. */
bool listTapAllowed();

/* Let `obj` answer presses up to `grow_x` px beside it and `grow_y` px above and below it. */
void growHitArea(lv_obj_t *obj, int32_t grow_x, int32_t grow_y);

/*
 * **Input**: Back and the field side by side across the top, a line of context, and the keypad
 * under them.
 *
 * The keypad is the one screen with more than four targets, because a passphrase needs the
 * alphabet. It takes everything under the context line, which makes its keys 104x69 on the letter
 * rows: the biggest the panel holds, and short of `TOUCH_MIN` in height by 27 px. Tapping the field
 * shows or hides the passphrase, so the field is the reveal control and no separate small button is
 * needed.
 *
 * `lv_textarea` owns the cursor, scrolling and password masking, and `lv_buttonmatrix` owns hit
 * testing. The keypad's layout is `pulse_keypad_model.h`. `keyboard` raises `LV_EVENT_READY` when
 * submitted and `LV_EVENT_CANCEL` when `cancel` is tapped (through `pulse_keypad::cancel`, called by
 * the input's owner).
 */
struct InputView {
	lv_obj_t *page = nullptr;
	lv_obj_t *subtitle = nullptr;
	lv_obj_t *field = nullptr;
	lv_obj_t *cancel = nullptr;
	lv_obj_t *keyboard = nullptr;
};
InputView buildInput(lv_obj_t *parent, const char *back_text, const char *placeholder);

/* ---------------------------------------------------------------------------------- the charge - */

/*
 * **Battery** — how much is left, in the metadata line, next to how old the reading is.
 *
 * Drawn out of rectangles rather than set in a symbol face, deliberately. LVGL's Montserrat builds
 * carry a battery glyph, and this panel has already been bitten twice by trusting a font's coverage:
 * the interpunct came out as a placeholder box in `pulse_feed_view.cpp` and the passphrase mask fell
 * back to an asterisk for the same reason. Four rectangles cannot be missing, scale exactly, and
 * cost no flash at all — a font step would.
 *
 * It sits on the *frame*, above both archetypes, so there is one charge readout on this device and
 * it does not move when the screen changes kind. That also makes it the obvious place to put the
 * power-off gesture: the chip is the only thing on the glass that is already about power.
 *
 * The size is a touch target first and a readout second. 132x36 is about 11mm across on this 322 ppi
 * glass, which is inside what a fingertip wants horizontally even though the panel has no room to
 * give it the same vertically.
 */
constexpr int32_t BATTERY_W = 132;
constexpr int32_t BATTERY_H = 36;

struct BatteryView {
	/* The whole chip, and the object a gesture attaches to. */
	lv_obj_t *chip = nullptr;
	lv_obj_t *shell = nullptr;
	lv_obj_t *cap = nullptr;
	lv_obj_t *fill = nullptr;
	lv_obj_t *text = nullptr;
};

/* What the chip says. Mirrors `pulse_power::Battery` by value rather than by include, for the same
 * reason `pulse_feed_view.h` mirrors `feed::Status`: the design system does not depend on a driver,
 * and the simulator can render this without one. */
struct BatteryCopy {
	bool show = false;
	int8_t percent = -1;
	bool charging = false;
	bool usb = false;
	uint16_t millivolts = 0;
	/* The percentage came from a voltage curve rather than the fuel gauge. Shown with a `~`, because
	 * a number nobody can check is worse than a number that says it is approximate. */
	bool estimated = false;
};

/* Whether two copies would draw the same chip. The voltage only shows when there is no percentage,
 * and then to 10 mV, so a reading that wobbles by a millivolt every five seconds is not a change. */
inline bool sameBattery(const BatteryCopy &a, const BatteryCopy &b)
{
	return a.show == b.show && a.percent == b.percent && a.charging == b.charging && a.usb == b.usb &&
	       a.estimated == b.estimated &&
	       (a.percent >= 0 || a.millivolts / 10u == b.millivolts / 10u);
}

BatteryView buildBattery(lv_obj_t *parent, int32_t x, int32_t y);
void applyBattery(const BatteryView &view, const BatteryCopy &copy);

}  // namespace pulse_design

#endif /* ANCHOR_PULSE_DESIGN_H */
