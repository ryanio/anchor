#ifndef ANCHOR_PULSE_FIDGET_H
#define ANCHOR_PULSE_FIDGET_H

#include <lvgl.h>
#include <stddef.h>

#include "pulse_feed_view.h"

/*
 * Spin, in Market: a wheel to flick. Drag it round with a finger and let go, or tap it for a random spin; it coasts,
 * slows, ticks past each line and settles on one slice, which is one of the trending tokens the feed
 * already has (or, offline, one of the dated snapshot's, labelled with its day).
 *
 * It fetches nothing and decides nothing about money: the price and change it shows are the feed's
 * formatted strings, copied when the feed refreshes.
 *
 * Built the way the companion is: its objects exist only while it is on screen, and the wheel is one
 * canvas whose pixels are in PSRAM, so it costs internal RAM only while it is open. Only the canvas repaints
 * while the wheel moves; the words under it change when the slice under the pointer does.
 */
namespace pulse_fidget {

void begin();
void open();
bool active();

/* The latest trending tokens. Copied; safe to call every refresh. `snapshot` says they are the dated
 * offline snapshot rather than a live list, and the wheel labels them with its day. */
void setItems(const pulse_feed_view::Token *tokens, size_t count, bool snapshot = false);

}  // namespace pulse_fidget

#endif /* ANCHOR_PULSE_FIDGET_H */
