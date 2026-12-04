#ifndef ANCHOR_PULSE_EXAMPLE_H
#define ANCHOR_PULSE_EXAMPLE_H

/*
 * A template screen: copy these two files, rename `pulse_example`, and fill in `populate()`.
 * `README.md` ("Add a screen") walks through wiring it up.
 *
 * ## Which of the two lifecycles, and why this one
 *
 * The firmware has two ways of owning a screen:
 *
 *   1. **Built once, kept.** `pulse_explore` and `pulse_wifi` build their objects at boot and only
 *      update them. Cheap to show, but every object sits in the LVGL pool for the life of the unit,
 *      shown or not.
 *   2. **Built per visit.** `pulse_companion` and `pulse_fidget` keep one empty screen object, build
 *      their children on `LV_EVENT_SCREEN_LOAD_START` and delete them on `LV_EVENT_SCREEN_UNLOADED`.
 *
 * New screens should use the second. The pool's tightest moment is the 32-network Wi-Fi scan, and the
 * companion, built once and kept, is what ran it out and crashed (`docs/devices-esp32.md`, "The
 * companion"). A screen that is not showing should cost nothing but its screen object. Building on
 * each visit costs a few milliseconds on a screen change, where nobody can feel it, and it also means
 * a screen can never show stale objects from its last visit. Keep anything that must survive a visit
 * (the data you show) in plain variables, not in LVGL objects.
 *
 * It is compiled into the firmware and into the simulator (`--example` opens it), so it cannot rot,
 * but nothing on the device opens it.
 */
namespace pulse_example {

/* Create the (empty) screen object and hook its lifecycle. Call once from `setup()`. */
void begin();

/* Show it, remembering the screen to go back to. */
void open();

bool active();

/* Hand it new data at any time. Copied; shown now if the screen is up, or on the next visit. */
void setCount(unsigned count);

}  // namespace pulse_example

#endif /* ANCHOR_PULSE_EXAMPLE_H */
