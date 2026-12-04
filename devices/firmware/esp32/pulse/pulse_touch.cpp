#include "pulse_touch.h"

#include <Arduino.h>
#include <Wire.h>
#include <stdlib.h>

#include "../app/sensors.h"

namespace pulse_touch {

namespace {

constexpr uint8_t TOUCH_ADDR = 0x15;

/*
 * The register map, spelled the way `app/sensors.cpp` spells it so the two can be compared at a
 * glance: 0x01 is the gesture register, 0x02 the finger count, and 0x03..0x06 the twelve-bit x and
 * y as high nibble / low byte pairs. The gesture register itself is deliberately unread — parts in
 * this family differ over whether it is populated at all without extra configuration, while the
 * coordinates are always there, which is the finding `sensors/` came back with.
 */
constexpr uint8_t REG_FINGERS = 0x02;
constexpr uint8_t REG_XH = 0x03;
constexpr uint8_t REG_XL = 0x04;
constexpr uint8_t REG_YH = 0x05;
constexpr uint8_t REG_YL = 0x06;

/*
 * The identity mapping, and what it rests on.
 *
 * Nothing here rotates, flips or scales the controller's numbers. When this was written the CST820 on
 * this board had never produced a coordinate, so the identity was a placeholder. It has since been
 * used on the glass: on 2026-09-25 the keypad typed what was tapped, list rows opened under the
 * finger and the edge buttons were reported as hard to hit rather than as answering somewhere else
 * (`docs/devices-esp32.md`, "Touch lag, measured"). That is one V2 unit. A unit whose taps land
 * mirrored is the case this function exists for.
 */
inline int16_t mapX(int16_t raw) { return raw; }
inline int16_t mapY(int16_t raw) { return raw; }

bool seen = false;

/*
 * One register, with a stop rather than a repeated start between the address and the read.
 *
 * Copied in shape, not in code, from `app/sensors.cpp`, whose read is file-static. This is the
 * access pattern `sensors/` proved on this chip: it answered these registers one at a time while
 * refusing a six-byte burst from 0x01.
 */
int readReg(uint8_t reg)
{
	Wire.beginTransmission(TOUCH_ADDR);
	Wire.write(reg);
	if (Wire.endTransmission(true) != 0) return -1;
	if (Wire.requestFrom((int)TOUCH_ADDR, 1) != 1) return -1;
	return Wire.read();
}

/*
 * The five registers from 0x02 in one transaction: finger count, then x and y.
 *
 * That refusal was measured with the controller held in reset (its reset line on the TCA9554 had not
 * been found yet, so it never scanned the panel), and it was a burst from 0x01, the gesture register.
 * Neither is the situation now, so it says nothing either way about a burst from 0x02 on a running
 * controller. One transaction instead of five is the difference between ~0.6 ms and ~0.15 ms of bus
 * time per read at 400 kHz, sixty-odd times a second, on the loop that draws.
 *
 * It is not trusted on that argument. `read()` starts in `Mode::Checking`, where every sample with a
 * finger down is read both ways and compared; `BURST_AGREE` agreeing samples switch it to burst, and
 * one short read or `BURST_DISAGREE` disagreements put it back on single registers for good. Both
 * outcomes print once, so the first flash says which this unit uses.
 */
bool readBurst(uint8_t out[5])
{
	Wire.beginTransmission(TOUCH_ADDR);
	Wire.write(REG_FINGERS);
	if (Wire.endTransmission(true) != 0) return false;
	if (Wire.requestFrom((int)TOUCH_ADDR, 5) != 5) return false;
	for (int i = 0; i < 5; i++) {
		const int value = Wire.read();
		if (value < 0) return false;
		out[i] = (uint8_t)value;
	}
	return true;
}

enum class Mode : uint8_t { Checking, Burst, Single };
Mode mode = Mode::Checking;
uint8_t agreed = 0;
uint8_t disagreed = 0;
constexpr uint8_t BURST_AGREE = 8;
constexpr uint8_t BURST_DISAGREE = 3;
/* The finger moves between the burst and the single reads that follow it, so "the same sample" is
 * within a few pixels rather than equal. A wrong register order is hundreds of pixels out. */
constexpr int16_t BURST_TOLERANCE = 12;

/* Twelve bits: the low nibble of the high byte carries bits 11..8. */
int16_t coord(int high, int low)
{
	return (int16_t)(((high & 0x0F) << 8) | (low & 0xFF));
}

struct Sample {
	bool answered = false; /* the bus answered at all */
	int fingers = 0;
	int16_t x = 0;
	int16_t y = 0;
	bool haveXY = false;
};

Sample readSingles()
{
	Sample sample;
	sample.fingers = readReg(REG_FINGERS);
	sample.answered = sample.fingers >= 0;
	if (sample.fingers <= 0) return sample;
	const int xh = readReg(REG_XH);
	const int xl = readReg(REG_XL);
	const int yh = readReg(REG_YH);
	const int yl = readReg(REG_YL);
	if (xh < 0 || xl < 0 || yh < 0 || yl < 0) return sample;
	sample.x = coord(xh, xl);
	sample.y = coord(yh, yl);
	sample.haveXY = true;
	return sample;
}

void settle(Mode next, const char *why)
{
	mode = next;
	Serial.printf("anchor-pulse-lvgl: touch reads %s (%s)\n", next == Mode::Burst ? "burst" : "single",
	              why);
}

Sample readSample()
{
	if (mode == Mode::Single) return readSingles();

	uint8_t raw[5];
	const bool burst = readBurst(raw);
	if (mode == Mode::Burst) {
		if (!burst) return readSingles(); /* one bad transaction is not a verdict */
		Sample sample;
		sample.answered = true;
		sample.fingers = raw[0];
		if (sample.fingers > 0) {
			sample.x = coord(raw[1], raw[2]);
			sample.y = coord(raw[3], raw[4]);
			sample.haveXY = true;
		}
		return sample;
	}

	/* Checking: the single reads are the answer, and the burst is compared against them. */
	const Sample single = readSingles();
	if (!single.haveXY) return single;
	if (!burst) {
		settle(Mode::Single, "the burst read came back short");
		return single;
	}
	const int16_t bx = coord(raw[1], raw[2]);
	const int16_t by = coord(raw[3], raw[4]);
	const bool same = raw[0] > 0 && abs(bx - single.x) <= BURST_TOLERANCE &&
	                  abs(by - single.y) <= BURST_TOLERANCE;
	if (same) {
		if (++agreed >= BURST_AGREE) settle(Mode::Burst, "it matched single reads 8 times");
	} else if (++disagreed >= BURST_DISAGREE) {
		settle(Mode::Single, "it disagreed with single reads");
	}
	return single;
}

}  // namespace

void begin()
{
	/*
	 * Everything this needs from the bus, `sensors::begin()` already does — and one thing it does
	 * that nothing else in this tree knows to do.
	 *
	 * It brings `Wire` up on SDA=15/SCL=14 at 400 kHz (the pins `probe/` measured, not the Arduino
	 * defaults that once had this project reporting a board with a screen on it as having none),
	 * bounds the I2C timeout at 20 ms, holds TP_INT at its idle level, and then releases the touch
	 * controller's reset through the TCA9554 expander at 0x20. That last one is the whole reason
	 * this call is here rather than three lines of `Wire.begin()`: the reset is not a GPIO, nothing
	 * in this firmware had any other reason to talk to that expander, and without it the part sits
	 * with its interface alive and its panel scan never started — which looks exactly like a working
	 * driver reading a chip that has nothing to say.
	 */
	sensors::begin();
}

/*
 * A lift is only believed after 40ms of no finger, and the rest of the time the last coordinate
 * stands.
 *
 * This part reports a momentary zero finger count in the middle of a contact that never ended.
 * `app/sensors.cpp` found that on this exact controller and says so — its `LIFT_SETTLE_MS` exists
 * for no other reason — and this driver, written fresh for LVGL because `sensors::poll()` reports
 * gestures rather than raw state, did not inherit the finding. Reading the register straight through
 * is what a datasheet would suggest and it is wrong on this silicon.
 *
 * What that cost, on the glass: LVGL takes each dropout as a release, so a press and hold became
 * press, release, press, release several times a second. The popover that magnifies the key under a
 * fingertip never survived long enough to be drawn — reported from the desk as "tap and hold does
 * nothing" — and the same flicker would have made list scrolling and any future drag unreliable, in
 * ways far harder to attribute than a missing popover.
 *
 * So a dropout holds the previous coordinate rather than ending the touch, and only 40ms of silence
 * ends it. The cost of being wrong in this direction is a release reported 40ms late, against a tap
 * that silently becomes four.
 */
constexpr uint32_t LIFT_SETTLE_MS = 40;

/*
 * While a lift is being settled, a finger that was moving keeps moving at its last speed.
 *
 * LVGL's fling is a running average of the last few reads' movement, halved at every read
 * (`scroll_throw_vect` in `lv_indev.c`). Holding the last coordinate through the settle window fed it
 * two or three reads of zero movement at 15 ms each, which cut a flick to a quarter or an eighth of
 * its speed before the release arrived: the Wi-Fi list barely moved after a swipe, reported from the
 * desk as "doesn't scroll smoothly or a lot". Carrying the last step forward keeps that speed.
 *
 * Two limits on it, both about where the contact *ends*:
 *
 *   - Only a step of `CARRY_MIN_STEP` px or more is carried. A finger resting on a button jitters by a
 *     pixel or two; carried for three reads that became up to nine pixels of travel, close to the
 *     10 px at which LVGL turns a press into a scroll and swallows the tap.
 *   - The release is reported at the last coordinate the controller actually gave, not at the end
 *     of the carried path. LVGL uses the release point for the click and the hover that follow it,
 *     and a point past where the finger lifted is a point nobody touched.
 */
constexpr int16_t CARRY_MIN_STEP = 4;

bool read(int16_t *x, int16_t *y)
{
	static bool down = false;
	static int16_t last_x = 0;      /* what LVGL was last told, possibly carried forward */
	static int16_t last_y = 0;
	static int16_t real_x = 0;      /* the controller's own last coordinate */
	static int16_t real_y = 0;
	static int16_t step_x = 0;
	static int16_t step_y = 0;
	static uint32_t quiet_since = 0;

	const Sample sample = readSample();

	if (!sample.answered || sample.fingers <= 0) {
		/* No answer and no finger are still the same answer — but neither one ends a contact until
		 * it has persisted. See above. */
		if (!down) return false;
		if (quiet_since == 0) quiet_since = millis();
		if (millis() - quiet_since < LIFT_SETTLE_MS) {
			const bool moving = abs(step_x) >= CARRY_MIN_STEP || abs(step_y) >= CARRY_MIN_STEP;
			if (moving) {
				last_x = (int16_t)(last_x + step_x);
				last_y = (int16_t)(last_y + step_y);
			}
			if (x != nullptr) *x = last_x;
			if (y != nullptr) *y = last_y;
			return true;
		}
		down = false;
		quiet_since = 0;
		step_x = 0;
		step_y = 0;
		last_x = real_x;
		last_y = real_y;
		/* The lift, at the point the finger actually left. `released(x, y)` in the header. */
		if (x != nullptr) *x = real_x;
		if (y != nullptr) *y = real_y;
		return false;
	}

	if (!sample.haveXY) {
		/* A finger is there and the coordinate registers did not answer. Holding the last position
		 * is better than dropping the contact for one bad read, for the same reason as above. */
		if (!down) return false;
		if (x != nullptr) *x = last_x;
		if (y != nullptr) *y = last_y;
		return true;
	}

	seen = true;
	const int16_t now_x = mapX(sample.x);
	const int16_t now_y = mapY(sample.y);
	/* The controller can report the same sample to two reads in a row; keep the last real step
	 * rather than letting a repeat zero it. A new contact starts with no step. */
	if (!down) {
		step_x = 0;
		step_y = 0;
	} else if (now_x != real_x || now_y != real_y) {
		step_x = (int16_t)(now_x - real_x);
		step_y = (int16_t)(now_y - real_y);
	}
	down = true;
	quiet_since = 0;
	real_x = last_x = now_x;
	real_y = last_y = now_y;
	if (x != nullptr) *x = last_x;
	if (y != nullptr) *y = last_y;
	return true;
}

bool everSeen()
{
	return seen;
}

}  // namespace pulse_touch
