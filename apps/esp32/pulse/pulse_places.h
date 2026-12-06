#ifndef ANCHOR_PULSE_PLACES_H
#define ANCHOR_PULSE_PLACES_H

#include "../../shell/places.h"

/*
 * Play and Market, the two places that are a choice between activities.
 *
 * Each is a header and two full-width tiles: Play holds Party and Floor Guess, Market holds Trending
 * and Spin. Me (`pulse_me`) and Settings (`pulse_settings`) have screens of their own; `open` sends
 * them there, so the home grid can open any place by its `shell::Place`.
 *
 * A place's screen is built when opened and deleted when left, like Settings, so it holds no LVGL
 * pool while nobody is looking at it.
 */
namespace pulse_places {

using Action = void (*)();

struct Actions {
	Action party = nullptr;
	Action floor = nullptr;
	Action trending = nullptr;
	Action spin = nullptr;
	Action me = nullptr;
	Action settings = nullptr;
};

void begin(const Actions &actions);
void open(shell::Place place);

/* What the Market's Trending tile says under its name: live, or the snapshot's day. */
void setTrendingNote(const char *note);

}  // namespace pulse_places

#endif /* ANCHOR_PULSE_PLACES_H */
