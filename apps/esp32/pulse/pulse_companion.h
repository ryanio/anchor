#ifndef ANCHOR_PULSE_COMPANION_H
#define ANCHOR_PULSE_COMPANION_H

#include <lvgl.h>

#include "pulse_companion_model.h"

/*
 * The companion, drawn: a character on its own LVGL screen that blinks, breathes, reacts to the
 * readings, and says one of them each time it is tapped. See `pulse_companion_model.h` for what it
 * reacts to and why none of it is invented.
 *
 * It owns its screen the way Explore does. `open()` loads it; Explore's Back returns to it because
 * Explore remembers whichever screen opened it.
 */
namespace pulse_companion {

using Action = void (*)();

void begin(Action openExplore, Action openWifi, Action openFidget = nullptr, Action openParty = nullptr,
           Action openGuess = nullptr);
void open();
bool active();

/* The empty glass behind the character, for gestures such as the Wi-Fi hold that belong on the home
 * screen. Builds the screen if it is not built yet. */
lv_obj_t *surface();

/* Called on each feed refresh with the latest readings. Cheap when nothing changed. */
void update(const Inputs &inputs);

/* The mood currently drawn, for tests and the simulator. */
Mood mood();

/*
 * Something happened to the unit itself rather than to the readings. Each one plays for a moment and
 * then the companion goes back to what the readings say. Only seen while the companion is on screen;
 * `pulse_charm` still wakes the panel and chirps if another screen is up.
 *
 *   - `Hop`: it was shaken. A happy hop.
 *   - `Tumble`: it was turned over. It drops, bounces, and its eyes roll ("Whoa!"). A real rotation
 *     would need a transform layer the size of the face out of the LVGL pool, so this is a fall.
 *   - `Charge`: a cable went in. Delighted, with a lightning bolt rising where the "z" would be.
 */
enum class Reaction : uint8_t { Hop, Tumble, Charge };
void react(Reaction reaction);

/* Move the face and caption by a few pixels, for the AMOLED's sake. See `pulse_charm::orbit`. */
void drift(int8_t dx, int8_t dy);

}  // namespace pulse_companion

#endif /* ANCHOR_PULSE_COMPANION_H */
