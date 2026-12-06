#ifndef ANCHOR_PULSE_FLOOR_H
#define ANCHOR_PULSE_FLOOR_H

#include <stddef.h>
#include <stdint.h>

#include "pulse_feed_view.h"

/*
 * Floor Guess: higher or lower, by touch. Opened from Play.
 *
 * One card is face up with its 24h volume or 24h move, the other face down; Higher or Lower is the
 * call. Right, and the turned card becomes the one to beat; wrong, and the streak ends. Every answer
 * goes to `pulse_me`, which keeps the best streak for Me. The deck and rules are `pulse_floor_model.h`; this file draws them.
 *
 * Works with no network at all: with no live list the deck is the dated snapshot, and the footer
 * says so. The screen lives for the whole run; its children are built when it loads and deleted when it unloads.
 */
namespace pulse_floor {

void begin();
void open();
bool active();

/* The latest live trending rows (none when the feed has not landed a list). Copied; the next game
 * takes them, never the one being played. */
void setLive(const pulse_feed_view::Token *tokens, size_t count);

/* Call every `loop()` pass: deals the next card a moment after a right call. */
void tick(uint32_t now);

}  // namespace pulse_floor

#endif /* ANCHOR_PULSE_FLOOR_H */
