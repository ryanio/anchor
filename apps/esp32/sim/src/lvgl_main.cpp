/*
 * The driver for the LVGL firmware: `pulse/`'s own `setup()` and `loop()`, on a desktop, with a
 * scripted finger and a camera.
 *
 * `main.cpp` does this for the blitter. This is the same harness pointed at the other firmware, and
 * the reason it is worth having at all is narrower and sharper than "a simulator is nice": **LVGL
 * work without one costs a flash-and-squint per change.** A layout is a hundred small decisions —
 * is that gap right, does that number clear that label, is the footer too loud — and each of them
 * costs a two-minute `arduino-cli compile`, a flash, a walk to the desk and a squint, on a board
 * somebody is using. Here it costs one command and a PNG you can open.
 *
 *   sim/lvgl.sh --shot /tmp/pulse --quit-after 4000
 *   sim/lvgl.sh --taps "184,120 300,300" --shot /tmp/pulse
 *
 * What is real: `pulse.ino` in full, `pulse_ui.cpp` in full, and LVGL 9.2.2 itself compiled against
 * the same `pulse/lv_conf.h` the board build uses — the same fonts, the same colour depth, the same
 * renderer. The flush callback is the firmware's own; it lands in `Arduino_CO5300`, which here is a
 * 368x448 RGB565 framebuffer that can write itself out as a PPM. What is simulated is the ring
 * around it: a counted clock, a panel with no glass, and a finger that lands where an argument says.
 *
 * Every frame is also described in words as it is written — every label LVGL is holding, its text,
 * its box, and whether it has run outside its parent — because the cheapest way to find a layout
 * bug in a headless run is to read what the screen says, and because a diff of that description is
 * a regression test somebody can actually write.
 */

#include <cstdio>
#include <cstdlib>
#include <cctype>
#include <cstring>
#include <string>
#include <vector>

#include "Arduino.h"
#include "Arduino_GFX_Library.h"
#include "Preferences.h"
#include "WiFi.h"
#include "Wire.h"
#include "esp_heap_caps.h"
#include "sim_touch.h"

#include "lvgl.h"
#include "src/misc/lv_event_private.h"
#include "src/widgets/buttonmatrix/lv_buttonmatrix_private.h"

#include "../../../shell/places.h"
#include "pulse_companion.h"
#include "pulse_design.h"
#include "pulse_fidget.h"
#include "pulse_party.h"
#include "pulse_floor.h"
#include "pulse_places.h"

namespace party_radio {
void simScene(const char *name);
}
#include "pulse_power.h"
#include "pulse_settings.h"
#include "pulse_ui.h"
#include "pulse_wifi.h"

/* `feed_sim.cpp`'s scenario selector. Declared rather than included because `feed.h` wants
 * Arduino types this file does not otherwise need. */
namespace feed {
void simScenario(const char *name);
}  // namespace feed

/* `pulse.ino` is compiled as itself — see `pulse_ino.cpp` — and these are what it owes any host. */
void setup();
void loop();
extern Arduino_CO5300 *simPanel();

namespace {

struct Step {
  int16_t x = 0;
  int16_t y = 0;
  bool touch = false;
  std::string feed;
  /* 0 is `pulse_touch_sim.cpp`'s default tap. Anything else is a hold, which is how a gesture
   * defined by duration — `pulse_wifi`'s 1.4 s way back into setup — gets driven at all. */
  uint32_t hold_ms = 0;
  /* `--drag`: the finger moves from (x, y) to (x2, y2) over `hold_ms`. */
  bool drag = false;
  int16_t x2 = 0;
  int16_t y2 = 0;
  /* `type:TEXT` in `--taps`: put TEXT in the visible text field, as if it had been keyed in. The
   * keypad's own taps are covered by the keypad scenarios; this is for flows that start after it. */
  std::string type;
};

std::vector<Step> script;
std::string shot_prefix;
std::vector<std::string> expectedVisible;
std::vector<std::string> expectedPrefixes;
/* Substrings the firmware must have written to Serial after boot, such as the health line. */
std::vector<std::string> expectedSerial;
uint32_t gap_ms = 1200;
/*
 * How long before the first scripted step. Two refresh periods would be enough to get a frame on
 * the panel, but the footer counts in whole seconds and a screenshot taken at t=100ms photographs
 * the boot state rather than the resting one — which is the picture somebody wants to look at.
 */
uint32_t lead_ms = 1500;
uint32_t quit_after_ms = 0;
bool quiet = false;
/* Report drawing past the rounded corners without failing, for surveying a layout. */
bool allow_corners = false;
/* Report targets under the touch grid's rules without failing. */
bool allow_small_targets = false;
int shot_index = 0;

/*
 * `--expect-steady-drag`: a drag moves the list and changes nothing else on the glass.
 *
 * LVGL marks the object under a finger pressed the moment it lands and only turns the press into a
 * scroll after 10 px of travel, so any pressed style that applies at once shows on the row a swipe
 * started on before the list moves. On the unit that read as the row flashing at the start of every
 * swipe. This takes the colour, filter and size of every object when a drag is queued and fails the
 * run if any of them differs on any pass while the finger is down or just after it lifts. It also
 * fails if nothing scrolled, so a drag that missed the list cannot pass by doing nothing.
 */
struct Look {
  lv_obj_t *obj = nullptr;
  uint32_t bg = 0;
  lv_opa_t filter = 0;
  int32_t grow_w = 0;
  int32_t grow_h = 0;
  int32_t scroll_y = 0;
};
bool expect_steady_drag = false;
std::vector<Look> drag_before;
uint32_t drag_watch_until = 0;
bool drag_scrolled = false;
std::vector<std::string> drag_changes;

Look lookOf(lv_obj_t *obj) {
  Look look;
  look.obj = obj;
  look.bg = lv_color_to_u32(lv_obj_get_style_bg_color(obj, LV_PART_MAIN));
  look.filter = lv_obj_get_style_color_filter_opa(obj, LV_PART_MAIN);
  look.grow_w = lv_obj_get_style_transform_width(obj, LV_PART_MAIN);
  look.grow_h = lv_obj_get_style_transform_height(obj, LV_PART_MAIN);
  look.scroll_y = lv_obj_get_scroll_y(obj);
  return look;
}

void collectLooks(lv_obj_t *obj, std::vector<Look> &out) {
  if (lv_obj_has_flag(obj, LV_OBJ_FLAG_HIDDEN)) return;
  out.push_back(lookOf(obj));
  const uint32_t n = lv_obj_get_child_count(obj);
  for (uint32_t i = 0; i < n; i++) collectLooks(lv_obj_get_child(obj, (int32_t)i), out);
}

void watchDrag(uint32_t hold_ms) {
  drag_before.clear();
  collectLooks(lv_screen_active(), drag_before);
  /* Past the lift by more than the release transition, so a highlight that lands late still counts. */
  drag_watch_until = millis() + hold_ms + 200;
}

void checkDrag() {
  if (drag_watch_until == 0) return;
  if (millis() > drag_watch_until) {
    drag_watch_until = 0;
    return;
  }
  std::vector<Look> now;
  collectLooks(lv_screen_active(), now);
  for (const Look &after : now) {
    for (const Look &before : drag_before) {
      if (before.obj != after.obj) continue;
      if (after.scroll_y != before.scroll_y) drag_scrolled = true;
      if (after.bg != before.bg || after.filter != before.filter || after.grow_w != before.grow_w ||
          after.grow_h != before.grow_h) {
        lv_area_t at;
        lv_obj_get_coords(after.obj, &at);
        char line[200];
        snprintf(line, sizeof(line),
                 "t=%ums state %x obj at (%d,%d) %dx%d: bg %06x->%06x filter %u->%u grow %d,%d->%d,%d",
                 (unsigned)millis(), (unsigned)lv_obj_get_state(after.obj), (int)at.x1, (int)at.y1, (int)lv_area_get_width(&at),
                 (int)lv_area_get_height(&at), (unsigned)before.bg, (unsigned)after.bg, (unsigned)before.filter,
                 (unsigned)after.filter, (int)before.grow_w, (int)before.grow_h, (int)after.grow_w,
                 (int)after.grow_h);
        drag_changes.emplace_back(line);
      }
      break;
    }
  }
}

/*
 * What the screen says, read out of LVGL's own object tree.
 *
 * Not out of the framebuffer, and not out of a text log the way `gfx_sim.cpp` keeps one for
 * `Arduino_GFX`'s `print()` — LVGL does not draw through that path at all, it renders glyphs into
 * pixels. So the tree is the honest source: `lv_label_get_text` is the string the widget is holding,
 * and `lv_obj_get_x/y/width/height` is the box it resolved to after styles and alignment. A layout
 * bug is almost always one of those two disagreeing with what was intended.
 *
 * The check it performs is the one that matters on a fixed-size panel: a box that pokes outside its
 * parent. LVGL will clip it silently and the render will simply be missing a digit.
 */
void describeTree(lv_obj_t *obj, int depth, lv_obj_t *root) {
  const int32_t x = lv_obj_get_x(obj);
  const int32_t y = lv_obj_get_y(obj);
  const int32_t w = lv_obj_get_width(obj);
  const int32_t h = lv_obj_get_height(obj);

  std::string indent((size_t)depth * 2 + 4, ' ');
  const bool is_label = lv_obj_check_type(obj, &lv_label_class);
  const char *text = is_label ? lv_label_get_text(obj) : nullptr;

  std::string warn;
  if (obj != root) {
    lv_obj_t *parent = lv_obj_get_parent(obj);
    if (parent != nullptr) {
      if (x < 0 || y < 0) warn += "  << STARTS OUTSIDE ITS PARENT";
      if (x + w > lv_obj_get_width(parent)) warn += "  << PAST ITS PARENT'S RIGHT EDGE";
      if (y + h > lv_obj_get_height(parent)) warn += "  << PAST ITS PARENT'S BOTTOM EDGE";
    }
  }

  if (is_label) {
    printf("%s%-6s (%3d,%3d) %3dx%-3d  \"%s\"%s\n", indent.c_str(), "label", (int)x, (int)y, (int)w,
           (int)h, text == nullptr ? "" : text, warn.c_str());
  } else {
    printf("%s%-6s (%3d,%3d) %3dx%-3d%s\n", indent.c_str(), obj == root ? "screen" : "obj", (int)x,
           (int)y, (int)w, (int)h, warn.c_str());
  }

  const uint32_t children = lv_obj_get_child_count(obj);
  for (uint32_t i = 0; i < children; i++) {
    describeTree(lv_obj_get_child(obj, i), depth + 1, root);
  }
}

// Check the active screen and its clipped viewport, not hidden labels retained in other pages.
bool visibleText(lv_obj_t *obj, const std::string &expected, lv_area_t viewport, bool prefix = false) {
  if (lv_obj_has_flag(obj, LV_OBJ_FLAG_HIDDEN)) return false;
  lv_area_t area;
  lv_obj_get_coords(obj, &area);
  area.x1 = area.x1 > viewport.x1 ? area.x1 : viewport.x1;
  area.y1 = area.y1 > viewport.y1 ? area.y1 : viewport.y1;
  area.x2 = area.x2 < viewport.x2 ? area.x2 : viewport.x2;
  area.y2 = area.y2 < viewport.y2 ? area.y2 : viewport.y2;
  if (area.x1 > area.x2 || area.y1 > area.y2) return false;
  if (lv_obj_check_type(obj, &lv_label_class) &&
      (prefix ? strncmp(lv_label_get_text(obj), expected.c_str(), expected.size()) == 0
              : expected == lv_label_get_text(obj)) &&
      lv_area_get_width(&area) > 0 && lv_area_get_height(&area) > 0) return true;
  for (uint32_t i = 0; i < lv_obj_get_child_count(obj); ++i) {
    if (visibleText(lv_obj_get_child(obj, i), expected, area, prefix)) return true;
  }
  return false;
}

/*
 * Everything drawn must sit on the glass, and the glass has rounded corners.
 *
 * The radius has never been measured: `docs/devices-esp32.md` records a heading at (12, 20) clipping
 * and one at (20, 20) not, which for a circular corner puts the radius between about 55 and 68 px.
 * 60 is the estimate used here until someone measures a unit. The second physical session reported
 * the corners cutting off the display, and the keypad's outer keys, 8 px from each side, were the
 * first thing this check found.
 */
constexpr int CORNER_R = 60;

bool onGlass(int x, int y) {
  const int w = 368, h = 448;
  if (x < 0 || y < 0 || x >= w || y >= h) return false;
  const int cx = x < CORNER_R ? CORNER_R : (x > w - 1 - CORNER_R ? w - 1 - CORNER_R : x);
  const int cy = y < CORNER_R ? CORNER_R : (y > h - 1 - CORNER_R ? h - 1 - CORNER_R : y);
  const int dx = x - cx, dy = y - cy;
  return dx * dx + dy * dy <= CORNER_R * CORNER_R;
}

/* A rounded rectangle's outermost drawn point toward a corner is 0.29 of its radius in from the box. */
bool boxOnGlass(const lv_area_t &a, int32_t radius) {
  const int32_t shortest = lv_area_get_width(&a) < lv_area_get_height(&a) ? lv_area_get_width(&a)
                                                                         : lv_area_get_height(&a);
  if (radius > shortest / 2) radius = shortest / 2;
  const int k = (int)(radius * 29 / 100);
  return onGlass(a.x1 + k, a.y1 + k) && onGlass(a.x2 - k, a.y1 + k) && onGlass(a.x1 + k, a.y2 - k) &&
         onGlass(a.x2 - k, a.y2 - k);
}

bool clip(lv_area_t &area, const lv_area_t &viewport) {
  area.x1 = area.x1 > viewport.x1 ? area.x1 : viewport.x1;
  area.y1 = area.y1 > viewport.y1 ? area.y1 : viewport.y1;
  area.x2 = area.x2 < viewport.x2 ? area.x2 : viewport.x2;
  area.y2 = area.y2 < viewport.y2 ? area.y2 : viewport.y2;
  return area.x1 <= area.x2 && area.y1 <= area.y2;
}

void offGlass(lv_obj_t *obj, lv_area_t viewport, std::vector<std::string> &found) {
  if (lv_obj_has_flag(obj, LV_OBJ_FLAG_HIDDEN)) return;
  lv_area_t area;
  lv_obj_get_coords(obj, &area);
  lv_area_t box = area;
  if (!clip(box, viewport)) return;
  const bool full = lv_area_get_width(&area) >= 360 && lv_area_get_height(&area) >= 440;
  const int32_t radius = lv_obj_get_style_radius(obj, LV_PART_MAIN);
  char where[160];
  if (lv_obj_check_type(obj, &lv_label_class)) {
    const char *text = lv_label_get_text(obj);
    if (text != nullptr && text[0] != '\0') {
      /* The text, not the label's box: a centred label is often far wider than what it says. */
      lv_point_t size;
      lv_text_get_size(&size, text, lv_obj_get_style_text_font(obj, LV_PART_MAIN),
                       lv_obj_get_style_text_letter_space(obj, LV_PART_MAIN),
                       lv_obj_get_style_text_line_space(obj, LV_PART_MAIN), lv_obj_get_content_width(obj),
                       LV_TEXT_FLAG_NONE);
      lv_area_t ink = box;
      const lv_text_align_t align = lv_obj_get_style_text_align(obj, LV_PART_MAIN);
      const int32_t spare = lv_area_get_width(&box) - size.x;
      if (spare > 0) {
        if (align == LV_TEXT_ALIGN_CENTER) {
          ink.x1 += spare / 2;
          ink.x2 = ink.x1 + size.x;
        } else if (align == LV_TEXT_ALIGN_RIGHT) {
          ink.x1 = ink.x2 - size.x;
        } else {
          ink.x2 = ink.x1 + size.x;
        }
      }
      if (size.y < lv_area_get_height(&ink)) ink.y2 = ink.y1 + size.y;
      if (!boxOnGlass(ink, 0)) {
        snprintf(where, sizeof(where), "label \"%.40s\" at (%d,%d)-(%d,%d)", text, (int)ink.x1,
                 (int)ink.y1, (int)ink.x2, (int)ink.y2);
        found.emplace_back(where);
      }
    }
  } else if (lv_obj_check_type(obj, &lv_buttonmatrix_class)) {
    const lv_buttonmatrix_t *matrix = (const lv_buttonmatrix_t *)obj;
    const int32_t keyRadius = lv_obj_get_style_radius(obj, LV_PART_ITEMS);
    for (uint32_t i = 0; i < matrix->btn_cnt; i++) {
      lv_area_t key = matrix->button_areas[i];
      lv_area_move(&key, area.x1, area.y1);
      if (clip(key, viewport) && !boxOnGlass(key, keyRadius)) {
        snprintf(where, sizeof(where), "key %u at (%d,%d)-(%d,%d)", (unsigned)i, (int)key.x1,
                 (int)key.y1, (int)key.x2, (int)key.y2);
        found.emplace_back(where);
      }
    }
  } else if (!full && (lv_obj_get_style_bg_opa(obj, LV_PART_MAIN) > LV_OPA_TRANSP ||
                       lv_obj_get_style_border_width(obj, LV_PART_MAIN) > 0)) {
    if (!boxOnGlass(box, radius)) {
      snprintf(where, sizeof(where), "object at (%d,%d)-(%d,%d)", (int)box.x1, (int)box.y1,
               (int)box.x2, (int)box.y2);
      found.emplace_back(where);
    }
  }
  /* Children are clipped to this object, so what they draw beyond it never reaches the glass. */
  for (uint32_t i = 0; i < lv_obj_get_child_count(obj); ++i) {
    offGlass(lv_obj_get_child(obj, i), box, found);
  }
}

/*
 * Every tap target on the final screen follows the touch grid (`pulse_design.h`).
 *
 * A target is a visible object that takes a tap: clickable, with a callback for a press or a click.
 * Each must be at least `TOUCH_MIN` square, except Back (`BACK_FLAG`) and a header action
 * (`HEADER_FLAG`), which are `BACK_W` x `BACK_H`.
 * A screen holds at most `TOUCH_MAX_TARGETS` besides Back, with a scrolling list counted once
 * however many rows it holds, and targets that do not overlap stand `TOUCH_GAP` apart. The keypad
 * (a button matrix) and the text field are exempt; the keypad's keys are as big as the glass allows,
 * and docs/devices-esp32.md says so.
 */
struct Target {
  lv_obj_t *obj;
  lv_area_t area;
  lv_area_t seen; /* the part not clipped away, which is what a neighbour's gap is measured to */
  bool back;
  bool header; /* Back or a header action: held to the header's height */
  lv_obj_t *list; /* the scrolling list it is a row of, or null */
};

bool takesTaps(lv_obj_t *obj) {
  if (!lv_obj_has_flag(obj, LV_OBJ_FLAG_CLICKABLE)) return false;
  const uint32_t n = lv_obj_get_event_count(obj);
  for (uint32_t i = 0; i < n; i++) {
    lv_event_dsc_t *dsc = lv_obj_get_event_dsc(obj, i);
    if (dsc == nullptr) continue;
    const lv_event_code_t code = (lv_event_code_t)(dsc->filter & ~LV_EVENT_PREPROCESS);
    if (code == LV_EVENT_CLICKED || code == LV_EVENT_SHORT_CLICKED || code == LV_EVENT_PRESSED ||
        code == LV_EVENT_ALL) {
      return true;
    }
  }
  return false;
}

void collectTargets(lv_obj_t *obj, lv_area_t viewport, lv_obj_t *list, std::vector<Target> &out) {
  if (lv_obj_has_flag(obj, LV_OBJ_FLAG_HIDDEN)) return;
  lv_area_t area;
  lv_obj_get_coords(obj, &area);
  lv_area_t seen = area;
  if (!clip(seen, viewport)) return;
  if (lv_obj_check_type(obj, &lv_buttonmatrix_class) || lv_obj_check_type(obj, &lv_textarea_class)) return;
  const bool full = lv_area_get_width(&area) >= 360 && lv_area_get_height(&area) >= 440;
  if (!full && takesTaps(obj)) {
    const bool back = lv_obj_has_flag(obj, pulse_design::BACK_FLAG);
    out.push_back(Target{obj, area, seen, back, back || lv_obj_has_flag(obj, pulse_design::HEADER_FLAG), list});
  }
  const bool scrolls = !full && lv_obj_has_flag(obj, LV_OBJ_FLAG_SCROLLABLE) &&
                       lv_obj_get_scroll_dir(obj) != LV_DIR_NONE && lv_obj_get_child_count(obj) > 1;
  for (uint32_t i = 0; i < lv_obj_get_child_count(obj); ++i) {
    collectTargets(lv_obj_get_child(obj, i), seen, scrolls ? obj : list, out);
  }
}

bool nests(const lv_area_t &a, const lv_area_t &b) {
  return a.x1 <= b.x1 && a.y1 <= b.y1 && a.x2 >= b.x2 && a.y2 >= b.y2;
}

void checkTargets(lv_obj_t *active, lv_obj_t *overlay, lv_area_t viewport, std::vector<std::string> &found) {
  std::vector<Target> targets;
  collectTargets(overlay, viewport, nullptr, targets);
  /* A confirmation on the top layer is modal: only its targets can be reached. */
  if (targets.empty()) collectTargets(active, viewport, nullptr, targets);
  char line[200];
  std::vector<lv_obj_t *> counted;
  for (const Target &t : targets) {
    const int32_t w = lv_area_get_width(&t.area);
    const int32_t h = lv_area_get_height(&t.area);
    const int32_t min_w = t.header ? pulse_design::BACK_W : pulse_design::TOUCH_MIN;
    const int32_t min_h = t.header ? pulse_design::BACK_H : pulse_design::TOUCH_MIN;
    printf("  target %s(%d,%d) %dx%d\n", t.back ? "back " : "", (int)t.area.x1, (int)t.area.y1, (int)w, (int)h);
    if (w < min_w || h < min_h) {
      snprintf(line, sizeof(line), "%s at (%d,%d) is %dx%d, under %dx%d", t.back ? "Back" : "target",
               (int)t.area.x1, (int)t.area.y1, (int)w, (int)h, (int)min_w, (int)min_h);
      found.emplace_back(line);
    }
    if (t.back) continue;
    lv_obj_t *unit = t.list != nullptr ? t.list : t.obj;
    bool seen = false;
    for (lv_obj_t *c : counted) seen = seen || c == unit;
    if (!seen) counted.push_back(unit);
  }
  if (counted.size() > (size_t)pulse_design::TOUCH_MAX_TARGETS) {
    snprintf(line, sizeof(line), "%u targets besides Back, more than %d", (unsigned)counted.size(),
             (int)pulse_design::TOUCH_MAX_TARGETS);
    found.emplace_back(line);
  }
  for (size_t i = 0; i < targets.size(); i++) {
    for (size_t j = i + 1; j < targets.size(); j++) {
      const lv_area_t &a = targets[i].seen;
      const lv_area_t &b = targets[j].seen;
      if (nests(a, b) || nests(b, a)) continue;
      const int32_t dx = a.x2 < b.x1 ? b.x1 - a.x2 - 1 : (b.x2 < a.x1 ? a.x1 - b.x2 - 1 : -1);
      const int32_t dy = a.y2 < b.y1 ? b.y1 - a.y2 - 1 : (b.y2 < a.y1 ? a.y1 - b.y2 - 1 : -1);
      const int32_t gap = dx > dy ? dx : dy;
      if (gap < pulse_design::TOUCH_GAP) {
        snprintf(line, sizeof(line), "targets at (%d,%d) and (%d,%d) are %d px apart, under %d", (int)a.x1,
                 (int)a.y1, (int)b.x1, (int)b.y1, (int)gap, (int)pulse_design::TOUCH_GAP);
        found.emplace_back(line);
      }
    }
  }
}

void describe() {
  Arduino_CO5300 *panel = simPanel();
  printf("  panel %dx%d  brightness %u/255%s%s\n", (int)panel->simWidth(), (int)panel->simHeight(),
         (unsigned)panel->simBrightness(),
         panel->simBrightness() == 0 ? "  (dark: nothing is visible on the glass)" : "",
         panel->simDisplayOn() ? "" : "  (display off, asleep)");
  lv_obj_t *screen = lv_screen_active();
  if (screen != nullptr) describeTree(screen, 0, screen);
}

void capture() {
  Arduino_CO5300 *panel = simPanel();
  printf("frame %02d  t=%ums\n", shot_index, (unsigned)millis());
  describe();
  if (shot_prefix.empty()) {
    shot_index++;
    return;
  }
  char path[512];
  snprintf(path, sizeof(path), "%s-%02d.ppm", shot_prefix.c_str(), shot_index++);
  if (!panel->simWritePpm(path)) {
    printf("sim: could not write %s\n", path);
    return;
  }
  printf("  wrote %s\n", path);
}

lv_obj_t *visibleTextarea(lv_obj_t *obj) {
  if (obj == nullptr || lv_obj_has_flag(obj, LV_OBJ_FLAG_HIDDEN)) return nullptr;
  if (lv_obj_check_type(obj, &lv_textarea_class)) return obj;
  for (uint32_t i = 0; i < lv_obj_get_child_count(obj); ++i) {
    lv_obj_t *found = visibleTextarea(lv_obj_get_child(obj, i));
    if (found != nullptr) return found;
  }
  return nullptr;
}

void parseTaps(const char *spec) {
  std::string text(spec);
  size_t at = 0;
  while (at < text.size()) {
    while (at < text.size() && (text[at] == ' ' || text[at] == ',')) at++;
    if (at >= text.size()) break;
    const size_t end = text.find(' ', at);
    const std::string one = text.substr(at, end == std::string::npos ? std::string::npos : end - at);
    int x = 0;
    int y = 0;
    if (one.rfind("type:", 0) == 0) {
      Step step;
      step.type = one.substr(5);
      script.push_back(step);
    } else if (sscanf(one.c_str(), "%d,%d", &x, &y) == 2) {
      Step step;
      step.touch = true;
      step.x = (int16_t)x;
      step.y = (int16_t)y;
      script.push_back(step);
    }
    if (end == std::string::npos) break;
    at = end + 1;
  }
}

/*
 * `--networks "A:-40,B:-70:open"`, the same spelling `main.cpp` uses for the blitter's harness.
 *
 * Copied in shape rather than factored out: the two drivers are two `main()`s that happen to agree
 * about one flag, and a shared parser would be a header between them for eleven lines. The spelling
 * matters more than the code — a scenario written for one harness should read the same in the other,
 * because the thing being compared is the two firmwares' behaviour.
 *
 * `strongest first is not assumed`: the order here is the order the radio reports, deliberately
 * unsorted, so that a picker claiming to sort has something to prove.
 */
void parseNetworks(const char *spec) {
  std::vector<SimNetwork> nets;
  std::string text(spec);
  size_t at = 0;
  while (at <= text.size()) {
    const size_t comma = text.find(',', at);
    const std::string entry =
        text.substr(at, comma == std::string::npos ? std::string::npos : comma - at);
    if (!entry.empty()) {
      SimNetwork net;
      const size_t first = entry.find(':');
      net.ssid = entry.substr(0, first);
      if (first != std::string::npos) {
        const size_t second = entry.find(':', first + 1);
        net.rssi = (int32_t)strtol(entry.substr(first + 1, second - first - 1).c_str(), nullptr, 10);
        if (second != std::string::npos) net.open = entry.substr(second + 1) == "open";
      }
      nets.push_back(net);
    }
    if (comma == std::string::npos) break;
    at = comma + 1;
  }
  WiFi.simSetNetworks(nets);
}

/*
 * `--battery 78,3860,usb,charging` — what the scripted AXP2101 in `Wire.h` answers with.
 *
 * Every field after the percentage is optional and order does not matter among the words. `none`
 * means no cell fitted, which is a real state for a unit on a bench cable and the one that shows
 * whether the chip can say so without printing a zero.
 */
void parseBattery(const char *spec) {
  SimPmu pmu;
  pmu.present = true;
  std::string text(spec);
  size_t at = 0;
  int field = 0;
  while (at <= text.size()) {
    const size_t comma = text.find(',', at);
    const std::string one =
        text.substr(at, comma == std::string::npos ? std::string::npos : comma - at);
    if (one == "usb") {
      pmu.usb = true;
    } else if (one == "charging") {
      pmu.usb = true;
      pmu.charging = true;
    } else if (one == "none") {
      pmu.battery = false;
    } else if (!one.empty()) {
      const long value = strtol(one.c_str(), nullptr, 10);
      if (field == 0) {
        pmu.percent = (int)value;
      } else {
        pmu.millivolts = (uint16_t)value;
      }
      field++;
    }
    if (comma == std::string::npos) break;
    at = comma + 1;
  }
  Wire.simSetPmu(pmu);
}

/*
 * `--imu "0:0,0,1000 3000:shake 4500:0,0,-1000"` — a timeline for the scripted QMI8658, in milli-g in
 * the chip's own axes. Each step holds from its time until the next. `shake` swings z sharply around
 * the pose before it. Registers, not silicon; see `sim/include/Wire.h`.
 */
void parseImu(const char *spec) {
  std::vector<SimImuStep> steps;
  std::string text(spec);
  size_t at = 0;
  while (at < text.size()) {
    while (at < text.size() && text[at] == ' ') at++;
    if (at >= text.size()) break;
    const size_t end = text.find(' ', at);
    const std::string one = text.substr(at, end == std::string::npos ? std::string::npos : end - at);
    SimImuStep step;
    unsigned when = 0;
    int x = 0;
    int y = 0;
    int z = 0;
    char word[16] = {0};
    if (sscanf(one.c_str(), "%u:%d,%d,%d", &when, &x, &y, &z) == 4) {
      step.at = when;
      step.x = (int16_t)x;
      step.y = (int16_t)y;
      step.z = (int16_t)z;
      steps.push_back(step);
    } else if (sscanf(one.c_str(), "%u:%15s", &when, word) == 2 && strcmp(word, "shake") == 0) {
      if (!steps.empty()) step = steps.back();
      step.at = when;
      step.shake = true;
      steps.push_back(step);
    }
    if (end == std::string::npos) break;
    at = end + 1;
  }
  Wire.simSetImu(steps);
}

void usage() {
  printf(
      "anchor pulse LVGL simulator\n"
      "  --taps \"X,Y X,Y\"   scripted touches, one every --gap ms, each held 160ms\n"
      "  --feed <state>     live|one|no-credentials|joining|fetching|disabled|failed|stale|\n"
      "                     lost|waiting\n"
      "  --tap X,Y           one more touch on the end of the script\n"
      "  --hold X,Y[,MS]     a touch held (default 1600ms), for duration gestures\n"
      "  --wait              a script slot that touches nothing (a frame of whatever happens next)\n"
      "  --gap MS            time between scripted steps (default 1200)\n"
      "  --lead MS           time before the first step (default 1500)\n"
      "  --shot PREFIX       write PREFIX-NN.ppm before every step and once at the end\n"
      "  --quit-after MS     stop this long after setup() returned\n"
      "  --wifi              report Wi-Fi attempts and saved fixture credentials\n"
      "  --power             report simulated power state and shutdown commands\n"
      "  --battery PCT[,MV][,usb][,charging][,none]  what the scripted AXP2101 answers; implies\n"
      "                      --power. Registers only, never silicon — see sim/include/Wire.h\n"
      "  --networks \"A:-40,B:-70:open\"  what a scan finds; strongest first is not assumed\n"
      "  --saved SSID:PASS   a unit that already has a network in NVS\n"
      "  --nvs PATH          where that store lives (default sim-nvs-pulse-lvgl.txt)\n"
      "  --scan-ms MS        how long a scan takes (default 1200)\n"
      "  --connect-ms MS     how long a join takes to resolve (default 2000)\n"
      "  --join-fail         every join fails, whatever was typed\n"
      "  --open-wifi         open Wi-Fi setup immediately, as the hold gesture would\n"
      "  --companion         open the companion screen after setup\n"
      "  --fidget            open Spin, the wheel, after setup\n"
      "  --place NAME        open a place after setup: play, market, me or settings\n"
      "  --party SCENE       open Party after setup with computer players: host, join or hostleft\n"
      "  --guess             open Floor Guess after setup\n"
      "  --drag X,Y,X2,Y2[,MS]  a finger that moves in a straight line, then lifts\n"
      "  --expect-steady-drag  fail if a drag changes any object's colour, filter or size, or\n"
      "                      scrolls nothing\n"
      "  --imu \"MS:X,Y,Z MS:shake ...\"  a timeline for the scripted QMI8658, milli-g\n"
      "  --plug-at MS        the USB cable goes in at MS (needs --battery for a PMU)\n"
      "  --codec             an ES8311 answers at 0x18, so the chirp path configures it\n"
      "  --expect-panel on|off  fail unless the panel ends awake or asleep\n"
      "  --allow-corners     report drawing past the rounded corners without failing\n"
      "  --allow-small-targets  report targets under the touch grid's rules without failing\n"
      "  --no-psram          refuse the SPIRAM allocation, to exercise the smaller draw buffer\n"
      "  --quiet             do not print the boot banner\n"
      "  --then-feed NAME    switch feed fixture as the next scripted step\n"
      "  --expect-visible T  fail unless exact label T is visible on the final screen (repeatable)\n"
      "  --expect-visible-prefix T  require a visible label beginning with T (repeatable)\n"
      "  --expect-serial T   fail unless the firmware printed T to Serial after boot (repeatable)\n");
}

}  // namespace

int main(int argc, char **argv) {
  setvbuf(stdout, nullptr, _IONBF, 0);
  std::string saved_ssid;
  std::string saved_pass;
  bool have_saved = false;
  bool wifi_wired = false;
  bool open_wifi = false;
  bool open_companion = false;
  bool open_settings = false;
  bool open_faces = false;
  const char *face_name = nullptr;
  bool power_wired = false;
  bool open_fidget = false;
  bool open_party = false;
  bool open_guess = false;
  const char *open_place = nullptr;
  std::string expected_panel;

  for (int i = 1; i < argc; i++) {
    const bool more = i + 1 < argc;
    const char *arg = argv[i];
    if (strcmp(arg, "--help") == 0 || strcmp(arg, "-h") == 0) {
      usage();
      return 0;
    } else if (strcmp(arg, "--taps") == 0 && more) {
      parseTaps(argv[++i]);
    } else if (strcmp(arg, "--tap") == 0 && more) {
      parseTaps(argv[++i]);
    } else if (strcmp(arg, "--hold") == 0 && more) {
      int x = 0;
      int y = 0;
      unsigned ms = 1600;
      if (sscanf(argv[++i], "%d,%d,%u", &x, &y, &ms) >= 2) {
        Step step;
        step.touch = true;
        step.x = (int16_t)x;
        step.y = (int16_t)y;
        step.hold_ms = ms;
        script.push_back(step);
      }
    } else if (strcmp(arg, "--drag") == 0 && more) {
      int x = 0;
      int y = 0;
      int x2 = 0;
      int y2 = 0;
      unsigned ms = 120;
      if (sscanf(argv[++i], "%d,%d,%d,%d,%u", &x, &y, &x2, &y2, &ms) >= 4) {
        Step step;
        step.touch = true;
        step.drag = true;
        step.x = (int16_t)x;
        step.y = (int16_t)y;
        step.x2 = (int16_t)x2;
        step.y2 = (int16_t)y2;
        step.hold_ms = ms;
        script.push_back(step);
      }
    } else if (strcmp(arg, "--imu") == 0 && more) {
      parseImu(argv[++i]);
    } else if (strcmp(arg, "--plug-at") == 0 && more) {
      Wire.simPlugAt((uint32_t)strtoul(argv[++i], nullptr, 10));
      power_wired = true;
    } else if (strcmp(arg, "--codec") == 0) {
      Wire.simSetCodec(true);
    } else if (strcmp(arg, "--party") == 0 && more) {
      party_radio::simScene(argv[++i]);
      open_party = true;
    } else if (strcmp(arg, "--guess") == 0) {
      open_guess = true;
    } else if (strcmp(arg, "--fidget") == 0) {
      open_fidget = true;
    } else if (strcmp(arg, "--place") == 0 && more) {
      open_place = argv[++i];
    } else if (strcmp(arg, "--expect-panel") == 0 && more) {
      expected_panel = argv[++i];
    } else if (strcmp(arg, "--then-feed") == 0 && more) {
      Step step;
      step.feed = argv[++i];
      script.push_back(step);
    } else if (strcmp(arg, "--wait") == 0) {
      script.push_back(Step{});
    } else if (strcmp(arg, "--gap") == 0 && more) {
      gap_ms = (uint32_t)strtoul(argv[++i], nullptr, 10);
    } else if (strcmp(arg, "--lead") == 0 && more) {
      lead_ms = (uint32_t)strtoul(argv[++i], nullptr, 10);
    } else if (strcmp(arg, "--shot") == 0 && more) {
      shot_prefix = argv[++i];
    } else if (strcmp(arg, "--quit-after") == 0 && more) {
      quit_after_ms = (uint32_t)strtoul(argv[++i], nullptr, 10);
    } else if (strcmp(arg, "--expect-visible") == 0 && more) {
      expectedVisible.emplace_back(argv[++i]);
    } else if (strcmp(arg, "--expect-serial") == 0 && more) {
      expectedSerial.emplace_back(argv[++i]);
    } else if (strcmp(arg, "--expect-visible-prefix") == 0 && more) {
      expectedPrefixes.emplace_back(argv[++i]);
    } else if (strcmp(arg, "--feed") == 0 && more) {
      feed::simScenario(argv[++i]);
    } else if (strcmp(arg, "--wifi") == 0) {
      wifi_wired = true;
    } else if (strcmp(arg, "--power") == 0) {
      power_wired = true;
    } else if (strcmp(arg, "--battery") == 0 && more) {
      parseBattery(argv[++i]);
      power_wired = true;
    } else if (strcmp(arg, "--expect-steady-drag") == 0) {
      expect_steady_drag = true;
    } else if (strcmp(arg, "--allow-corners") == 0) {
      allow_corners = true;
    } else if (strcmp(arg, "--allow-small-targets") == 0) {
      allow_small_targets = true;
    } else if (strcmp(arg, "--companion") == 0) {
      open_companion = true;
    } else if (strcmp(arg, "--settings") == 0) {
      open_settings = true;
    } else if (strcmp(arg, "--faces") == 0) {
      open_faces = true;
    } else if (strcmp(arg, "--face") == 0 && more) {
      face_name = argv[++i];
    } else if (strcmp(arg, "--open-wifi") == 0) {
      wifi_wired = true;
      open_wifi = true;
    } else if (strcmp(arg, "--networks") == 0 && more) {
      parseNetworks(argv[++i]);
    } else if (strcmp(arg, "--saved") == 0 && more) {
      const std::string spec = argv[++i];
      const size_t colon = spec.find(':');
      saved_ssid = spec.substr(0, colon);
      saved_pass = colon == std::string::npos ? "" : spec.substr(colon + 1);
      have_saved = true;
    } else if (strcmp(arg, "--nvs") == 0 && more) {
      Preferences::simSetPath(argv[++i]);
    } else if (strcmp(arg, "--scan-ms") == 0 && more) {
      WiFi.simSetScanMs((uint32_t)strtoul(argv[++i], nullptr, 10));
    } else if (strcmp(arg, "--connect-ms") == 0 && more) {
      WiFi.simSetConnectMs((uint32_t)strtoul(argv[++i], nullptr, 10));
    } else if (strcmp(arg, "--join-fail") == 0) {
      WiFi.simSetJoinAlwaysFails(true);
    } else if (strcmp(arg, "--no-psram") == 0) {
      simSetPsram(0);
    } else if (strcmp(arg, "--quiet") == 0) {
      quiet = true;
    } else {
      printf("sim: unknown argument %s\n", arg);
      usage();
      return 2;
    }
  }

  /*
   * No host on the cable, ever, and that is the scenario rather than an omission: this firmware
   * exists because these units have to work with nothing plugged into them. `Serial` is still
   * connected so the banner is captured — on the board `Serial.printf` into a disconnected HWCDC is
   * discarded, and a harness that silently threw the boot log away would hide the one place
   * `lv_mem_monitor` reports what `LV_MEM_SIZE` should actually be.
   */
  if (have_saved) {
    // Written before `setup()` runs, so this is a unit provisioned on some earlier boot rather than
    // one handed a credential mid-flight.
    Preferences prefs;
    prefs.begin("anchor-wifi", false);
    prefs.putString("ssid", String(saved_ssid.c_str()));
    prefs.putString("pass", String(saved_pass.c_str()));
    prefs.end();
  }

  Serial.simConnect(true);
  if (face_name != nullptr) {
    /* The store `pulse_settings` reads at boot, so a run can start already wearing a face. */
    Preferences prefs;
    prefs.begin("anchor-ui", false);
    prefs.putString("face", face_name);
    prefs.end();
  }
  setup();
  lv_log_register_print_cb([](lv_log_level_t, const char *message) {
    fputs(message, stderr);
    if (strstr(message, "Allocating layer buffer failed") != nullptr) {
      lv_mem_monitor_t memory;
      lv_mem_monitor(&memory);
      fprintf(stderr, "sim: layer allocation failed: free=%u largest=%u used=%u%%\n",
              (unsigned)memory.free_size, (unsigned)memory.free_biggest_size,
              (unsigned)memory.used_pct);
      abort();
    }
  });

  // setup() owns module initialization and event handlers. Repeating it here
  // registers gestures twice and tests a different boot from the actual device.
  if (open_wifi) pulse_wifi::open();
  if (open_companion) pulse_companion::open();
  if (open_settings) pulse_settings::openSettings();
  if (open_faces) pulse_settings::openFacePicker(true);
  if (open_fidget) pulse_fidget::open();
  if (open_place != nullptr) {
    bool known = false;
    for (uint8_t i = 0; i < shell::PLACE_COUNT; i++) {
      char lower[24];
      snprintf(lower, sizeof(lower), "%s", shell::PLACES[i].name);
      for (char *c = lower; *c; c++) *c = (char)tolower((unsigned char)*c);
      if (strcmp(lower, open_place) == 0) {
        pulse_places::open(shell::PLACES[i].place);
        known = true;
      }
    }
    if (!known) {
      printf("sim: unknown place %s\n", open_place);
      return 2;
    }
  }
  if (open_party) pulse_party::open();
  if (open_guess) pulse_floor::open();
  if (power_wired) printf("sim: %s\n", pulse_power::describe());

  if (!quiet) {
    printf("--- boot banner ---\n%s-------------------\n", Serial.simText().c_str());
  }

  /* Everything the firmware prints from here on is reported at the end, where a check can see it. */
  const size_t banner_end = Serial.simText().size();
  const uint32_t started = millis();
  if (quit_after_ms == 0) quit_after_ms = lead_ms + (uint32_t)(script.size() + 1) * gap_ms + 2000;

  size_t next_step = 0;
  uint32_t next_at = started + lead_ms;
  bool captured_tail = false;

  for (;;) {
    if (millis() >= next_at && next_step <= script.size()) {
      // A frame *before* the input, which is `main.cpp`'s order and the useful one: the picture
      // somebody was looking at when they decided to touch that spot.
      capture();
      if (next_step < script.size()) {
        const Step &step = script[next_step];
        if (!step.feed.empty()) {
          feed::simScenario(step.feed.c_str());
        } else if (!step.type.empty()) {
          lv_obj_t *field = visibleTextarea(lv_screen_active());
          printf("  type \"%s\"%s\n", step.type.c_str(), field == nullptr ? " (no field showing)" : "");
          if (field != nullptr) lv_textarea_set_text(field, step.type.c_str());
        } else if (step.touch) {
          if (step.drag) {
            printf("  drag (%d,%d) to (%d,%d) over %ums\n", (int)step.x, (int)step.y, (int)step.x2,
                   (int)step.y2, (unsigned)step.hold_ms);
            pulse_touch::simQueueDrag(step.x, step.y, step.x2, step.y2, step.hold_ms);
            if (expect_steady_drag) watchDrag(step.hold_ms);
          } else {
            printf("  touch (%d,%d)%s", (int)step.x, (int)step.y, step.hold_ms == 0 ? "\n" : "");
            if (step.hold_ms != 0) printf(" held %ums\n", (unsigned)step.hold_ms);
            pulse_touch::simQueuePress(step.x, step.y, step.hold_ms);
          }
        } else {
          printf("  wait\n");
        }
      }
      next_step++;
      next_at = millis() + gap_ms;
    }

    loop();
    checkDrag();
    /*
     * One millisecond per pass on top of whatever `loop()` slept.
     *
     * `pulse.ino`'s loop ends in `delay(...)`, which already advances this clock, so unlike the
     * blitter harness this is not the only thing moving time forward — it is what stops a pass that
     * happens to sleep zero from spinning. Time here is counted rather than measured, which is what
     * makes a run reproducible: the same arguments produce the same frames, byte for byte.
     */
    simAdvanceClock(1);

    if (millis() - started > quit_after_ms) {
      if (!captured_tail) {
        captured_tail = true;
        capture();
      }
      break;
    }
  }

  printf("sim: %u ms simulated, %d frames\n", (unsigned)(millis() - started), shot_index);
  if (power_wired) {
    /*
     * Whether the shutdown bit was written, which is otherwise entirely invisible here: the desktop
     * process keeps running, so a `powerOff()` that fired and a `powerOff()` that never ran produce
     * the same frames. The common-configuration byte is printed with it, because the other seven bits
     * surviving is the check that `powerOff()` read-modify-wrote rather than writing a bare 0x01.
     */
    const SimPmu &pmu = Wire.simPmu();
    printf("sim: AXP2101 0x10 = 0x%02X, power off %s\n", (unsigned)pmu.common_config,
           pmu.powered_off ? "COMMANDED" : "not commanded");
  }
  if (wifi_wired) {
    /*
     * What the radio was asked to join, and what the unit ended up remembering.
     *
     * These two lines together are the check that the credential written to NVS is the credential
     * that actually associated — the second of the seven bugs is invisible in a screenshot and
     * obvious here, because a failed join that still wrote something shows as an attempt with no
     * matching success and a store that is not empty.
     */
    for (const auto &attempt : WiFi.simAttempts()) {
      printf("sim: WiFi.begin(\"%s\", \"%s\") at t=%ums\n", attempt.ssid.c_str(),
             attempt.pass.c_str(), (unsigned)attempt.at);
    }
    Preferences prefs;
    prefs.begin("anchor-wifi", true);
    const String ssid = prefs.getString("ssid", "");
    const String pass = prefs.getString("pass", "");
    prefs.end();
    printf("sim: NVS holds ssid=\"%s\" pass=\"%s\"\n", ssid.c_str(), pass.c_str());
    printf("sim: pulse_wifi::status() = \"%s\"\n", pulse_wifi::status());
  }
  {
    lv_mem_monitor_t monitor;
    lv_mem_monitor(&monitor);
    printf("sim: lv_mem %u total, %u free, %u%% used, %u%% frag\n", (unsigned)monitor.total_size,
           (unsigned)monitor.free_size, (unsigned)monitor.used_pct, (unsigned)monitor.frag_pct);
    printf("sim: lv_mem peak %u bytes, largest free block %u bytes\n",
           (unsigned)monitor.max_used, (unsigned)monitor.free_biggest_size);
  }
  const std::string after_boot = Serial.simText().substr(banner_end);
  if (!after_boot.empty()) {
    printf("--- serial after boot ---\n%s-------------------------\n", after_boot.c_str());
  }
  for (const auto &expected : expectedSerial) {
    if (after_boot.find(expected) == std::string::npos) {
      fprintf(stderr, "sim: expected serial output missing: %s\n", expected.c_str());
      return 1;
    }
  }
  if (expect_steady_drag) {
    for (const auto &change : drag_changes) fprintf(stderr, "sim: changed during a drag: %s\n", change.c_str());
    if (!drag_changes.empty()) return 1;
    if (!drag_scrolled) {
      fprintf(stderr, "sim: --expect-steady-drag, but the drag scrolled nothing\n");
      return 1;
    }
  }
  if (!expected_panel.empty()) {
    const bool on = simPanel()->simDisplayOn();
    if ((expected_panel == "on") != on) {
      fprintf(stderr, "sim: expected the panel %s, it is %s\n", expected_panel.c_str(), on ? "on" : "off");
      return 1;
    }
  }
  lv_obj_t *active = lv_screen_active();
  lv_area_t viewport;
  lv_obj_get_coords(active, &viewport);
  /* The top layer too: the power confirmation draws there, over whichever screen is home. */
  lv_obj_t *overlay = lv_layer_top();
  {
    std::vector<std::string> found;
    offGlass(active, viewport, found);
    offGlass(overlay, viewport, found);
    for (const auto &item : found) {
      fprintf(stderr, "sim: drawn past the rounded corner (radius %d): %s\n", CORNER_R, item.c_str());
    }
    if (!found.empty() && !allow_corners) return 1;
  }
  {
    std::vector<std::string> found;
    checkTargets(active, overlay, viewport, found);
    for (const auto &item : found) fprintf(stderr, "sim: touch grid: %s\n", item.c_str());
    if (!found.empty() && !allow_small_targets) return 1;
  }
  for (const auto &expected : expectedVisible) {
    if (!visibleText(active, expected, viewport) && !visibleText(overlay, expected, viewport)) {
      fprintf(stderr, "sim: expected visible label missing: %s\n", expected.c_str());
      return 1;
    }
  }
  for (const auto &expected : expectedPrefixes) {
    if (!visibleText(active, expected, viewport, true) &&
        !visibleText(overlay, expected, viewport, true)) {
      fprintf(stderr, "sim: expected visible label prefix missing: %s\n", expected.c_str());
      return 1;
    }
  }
  return 0;
}
