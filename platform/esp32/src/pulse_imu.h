#ifndef ANCHOR_PULSE_IMU_H
#define ANCHOR_PULSE_IMU_H

#include <stdint.h>

#include "pulse_charm_model.h"

/*
 * The QMI8658 accelerometer, read about 25 times a second for the desk charm.
 *
 * `sensors/sensors.ino` proved this part on the measured unit: WHO_AM_I 0x05 at 0x6B on the shared
 * bus, its control registers reading back as written, and a 1.05 g gravity vector at the ±2 g scale.
 * This driver uses exactly that configuration (CTRL1 0x40, CTRL2 0x04, CTRL7 0x01) and that read (six
 * bytes from 0x35 with a repeated start), so nothing here is a new claim about the silicon. What *is*
 * new, and unmeasured, is which way up the chip sits relative to the glass; `pulse_charm::Motion`
 * learns that from touches rather than assuming it, and this file keeps what it learned in NVS.
 *
 * Nothing here pages, opens or scrolls anything. `app/sensors.h` argues that a display that sits on
 * a desk is made worse by a page that turns when somebody sets a mug down; motion here only wakes the
 * screen and moves the character.
 */
namespace pulse_imu {

/* Identify and configure the chip. Must run after `Wire` is up (`pulse_touch::begin()`). Returns
 * false, and stays quiet ever after, if nothing answers at 0x6B with 0x05. */
bool begin();

bool present();

/*
 * Read a sample if one is due and return what it means. `touching` says a finger is on the glass
 * right now, which is when the screen-up direction is learned. Costs one six-byte I2C read every
 * 40 ms and nothing in between.
 */
pulse_charm::MotionEvent tick(uint32_t now, bool touching);

/* Lying face down and still, as far as is known. False until the up direction has been learned. */
bool faceDown();

/* For the boot banner. */
const char *describe();

}  // namespace pulse_imu

#endif /* ANCHOR_PULSE_IMU_H */
