#pragma once

#include "pulse_feed_view.h"

// Trending, in Market: the trending list and a page per token, live or from the
// dated snapshot. It owns its LVGL screen and copies every string it retains;
// neither radio work nor parsing belongs in this layer.
namespace pulse_explore {
void begin();
void open();
void close();
bool active();
void update(const pulse_feed_view::Trending &trending, uint32_t now);
}  // namespace pulse_explore
