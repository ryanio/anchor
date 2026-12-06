#ifndef ANCHOR_PULSE_CHARM_H
#define ANCHOR_PULSE_CHARM_H

#include <stdint.h>

#include "pulse_charm_model.h"
#include "pulse_power.h"

/*
 * The unit as a desk charm: it dims and sleeps when nobody is using it, wakes when somebody does,
 * and its companion reacts to being handled.
 *
 *   - Untouched for 30 s the panel dims; after 3 minutes on battery or 15 on USB it switches off.
 *     A touch, a shake or a cable going in wakes it. The touch that wakes it does nothing else.
 *   - A shake makes the companion hop. Laid face down it sleeps at once; picked up it wakes.
 *     Turned over, the companion tumbles.
 *   - Plugged in to charge, the companion is delighted about it.
 *   - The companion's face and caption drift by two pixels every two minutes, so nothing static sits
 *     on the same AMOLED pixels for a whole offsite.
 *
 * The decisions are `pulse_charm_model.h`, tested on the desktop by `host/charm.cpp`. This file is the
 * wiring: it reads `pulse_imu` and `pulse_power`, tells the panel what to do through `Hooks`, and
 * asks `pulse_companion` and `pulse_audio` for the reactions.
 */
namespace pulse_charm {

struct Hooks {
	/* Set the panel's brightness, 0-100. */
	void (*brightness)(uint8_t percent) = nullptr;
	/* Switch the panel and LVGL's rendering off or back on. */
	void (*panel)(bool on) = nullptr;
};

void begin(const Hooks &hooks);

/*
 * A finger is on the glass. Returns false if this touch should be swallowed: it woke a dark panel,
 * and a person tapping a black screen to wake it did not mean to press whatever is under the finger.
 */
bool noteTouch();

/* Something other than a touch counts as use, such as a screen opening. */
void noteActivity();

bool screenOff();

/* Once per `loop()` pass. Cheap: an IMU read every 40 ms and integer comparisons otherwise. */
void tick(uint32_t now, const pulse_power::Battery &battery);

/* How bright the panel is while in use, 0-100; dimming and sleep work from it as before. Settings'
 * Brightness tile sets it. */
void setBrightness(uint8_t percent);
uint8_t brightness();

/* For the boot banner. */
const char *describe();

}  // namespace pulse_charm

#endif /* ANCHOR_PULSE_CHARM_H */
