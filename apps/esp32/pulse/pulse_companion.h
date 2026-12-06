#ifndef ANCHOR_PULSE_COMPANION_H
#define ANCHOR_PULSE_COMPANION_H

#include <lvgl.h>

#include "../../shell/places.h"
#include "pulse_companion_model.h"

/*
 * Home. A status line, the companion small beside your name and what it has to say, and the four
 * places (`shell::PLACES`) as a 2x2 grid of tiles. The companion blinks, breathes, reacts to the
 * readings, and moves on to its next line every few seconds. See `pulse_companion_model.h` for what
 * it reacts to and why none of it is invented.
 *
 * Every place remembers the screen that opened it, so its Back comes here.
 */
namespace pulse_companion {

using PlaceAction = void (*)(shell::Place place);

void begin(PlaceAction openPlace);
void open();
bool active();

/* The home screen's ground. Builds the screen if it is not built yet. */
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
